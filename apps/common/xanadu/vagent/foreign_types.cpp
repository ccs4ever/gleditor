#include "common/xanadu/vagent/foreign_types.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"

namespace xanadu::vagent {
namespace {

/// The payload a VLACE export carries its type in, as text in prefix form:
/// `(-> Int (List Int))` (vlace/types.hpp, schemeText).
constexpr std::string_view kVlaceTypes = "vlace.types";

/// One type of that text.
struct Scheme {
  std::string_view name;
  std::vector<Scheme> arguments;
};

/// How deep a type may nest; text past it says nothing here.
constexpr int kMaxDepth = 64;

std::optional<Scheme> readScheme(std::string_view &text, const int depth) {
  const auto skip = [&text] {
    text.remove_prefix(std::min(text.find_first_not_of(" \t\n"), text.size()));
  };
  const auto word = [&text] {
    const auto end  = std::min(text.find_first_of(" \t\n()"), text.size());
    const auto read = text.substr(0, end);
    text.remove_prefix(end);
    return read;
  };
  skip();
  if (text.empty() || depth > kMaxDepth) return std::nullopt;
  if (!text.starts_with('(')) {
    Scheme out{.name = word(), .arguments = {}};
    return out.name.empty() ? std::nullopt : std::optional{std::move(out)};
  }
  text.remove_prefix(1);
  skip();
  Scheme out{.name = word(), .arguments = {}};
  if (out.name.empty()) return std::nullopt;
  while (true) {
    skip();
    if (text.starts_with(')')) {
      text.remove_prefix(1);
      return out;
    }
    auto argument = readScheme(text, depth + 1);
    if (!argument) return std::nullopt;
    out.arguments.push_back(std::move(*argument));
  }
}

/// The type of a value an agent has none for: it holds the value in a Cell and
/// passes it on.
const Type kPassedOn{"<any>", {}};

/// Whether @p scheme is a type variable, which starts with a small letter.
bool isVariable(const Scheme &scheme) {
  return scheme.arguments.empty() && scheme.name.front() >= 'a' &&
         scheme.name.front() <= 'z';
}

/// Whether @p scheme is the foreign Bool. VAgent has no Bool: a direct one is
/// an Int here, and one inside a container is opaque rather than a wrong Int.
bool isBool(const Scheme &scheme) {
  return scheme.arguments.empty() && scheme.name == "Bool";
}
bool containsBool(const Scheme &scheme) {
  if (isBool(scheme)) return true;
  return std::ranges::any_of(scheme.arguments, containsBool);
}

/// The type here of a value of type @p scheme, or @p otherwise for one an agent
/// has no type for. A foreign Bool is an Int, 1 for true and 0 for false.
Type typeOf(const Scheme &scheme, const Type &otherwise) {
  if (scheme.name == "Int" || isBool(scheme)) return Type{"Int", {}};
  if (scheme.name == "Float") return Type{"Float", {}};
  if (scheme.name == "String") return Type{"Str", {}};
  if (scheme.name == "List" && scheme.arguments.size() == 1) {
    if (containsBool(scheme.arguments.front())) return otherwise;
    auto element = typeOf(scheme.arguments.front(), kPassedOn);
    if (element != kPassedOn) return Type{"List", {std::move(element)}};
  }
  return otherwise;
}

} // namespace

ForeignSignature
foreignSignature(const zigzag::vortex::VortexCore &core,
                 const zigzag::vortex::abi::ImportTarget &target) {
  namespace abi = zigzag::vortex::abi;
  ForeignSignature out{.parameters =
                           std::vector<Type>(target.link.maxFormals, kPassedOn),
                       .result = Type{"Int", {}}};
  out.boolParameters.assign(target.link.maxFormals, false);
  // A signed target carries its ABI signature. A direct Bool is an Int here,
  // converted at the call; a Bool inside a container stays opaque.
  if (target.signature) {
    for (std::size_t i = 0; i < target.signature->parameters.size() &&
                            i < out.boolParameters.size();
         ++i)
      out.boolParameters[i] = target.signature->parameters[i].type.kind ==
                              zigzag::vortex::abi::SignatureType::Kind::Bool;
    out.boolResult = target.signature->answer.kind ==
                     zigzag::vortex::abi::SignatureType::Kind::Bool;
  }
  const auto dims   = abi::findModuleDimensions(core);
  const auto module = abi::findModuleByPath(core, target.path);
  if (!dims || !module) return out;
  const auto symbol = abi::resolveExport(core, *dims, *module, target.key);
  if (!symbol) return out;
  const auto root = abi::payloadRoot(core, *dims, *symbol, kVlaceTypes);
  if (!root) return out;
  const std::string text = core.arena().textOf(*root);
  std::string_view rest  = text;
  const auto scheme      = readScheme(rest, 0);
  if (!scheme) return out;
  const Scheme *at = &*scheme;
  std::vector<std::string_view> variables;
  std::size_t parameter = 0;
  for (Type &outParameter : out.parameters) {
    if (at->name != "->" || at->arguments.size() != 2) return out;
    const Scheme &type = at->arguments[0];
    variables.push_back(isVariable(type) ? type.name : std::string_view{});
    outParameter                    = typeOf(type, kPassedOn);
    out.boolParameters[parameter++] = isBool(type);
    at                              = &at->arguments[1];
  }
  // A Bool nested in a list, function or composite answer cannot be converted
  // here, so the answer stays opaque rather than a mistyped Int.
  out.result     = containsBool(*at) && !isBool(*at) ? kPassedOn
                                                     : typeOf(*at, Type{"Int", {}});
  out.boolResult = isBool(*at);
  if (isVariable(*at))
    if (const auto same = std::ranges::find(variables, at->name);
        same != variables.end())
      out.sameAs = static_cast<std::size_t>(same - variables.begin());
  constexpr std::array<std::string_view, 5> plain{"Int", "Float", "String",
                                                  "Bool", "List"};
  out.pure = std::ranges::contains(plain, at->name);
  return out;
}

bool isBoolType(const zigzag::vortex::abi::SignatureType &type) {
  return type.kind == zigzag::vortex::abi::SignatureType::Kind::Bool;
}

bool containsBoolType(const zigzag::vortex::abi::SignatureType &type) {
  if (isBoolType(type)) return true;
  return std::ranges::any_of(type.parts, containsBoolType);
}

Type signatureType(const zigzag::vortex::abi::SignatureType &type) {
  using Kind = zigzag::vortex::abi::SignatureType::Kind;
  switch (type.kind) {
  case Kind::Int:
    return Type{"Int", {}};
  case Kind::Float:
    return Type{"Float", {}};
  case Kind::Bool:
    // VAgent has no Bool. A direct foreign Bool is an Int here, converted at
    // the import boundary.
    return Type{"Int", {}};
  case Kind::Str:
    return Type{"Str", {}};
  case Kind::List: {
    // Converting one Bool inside a list would need an element-wise copy.
    // Keep it opaque rather than mistyping it as List<Int>.
    if (type.parts.empty() || containsBoolType(type.parts.front()))
      return kPassedOn;
    const auto element = signatureType(type.parts.front());
    return element == kPassedOn ? kPassedOn : Type{"List", {element}};
  }
  case Kind::Function: {
    // A function's Bool parameters and answers would need conversion inside
    // its own calls. Keep such a function opaque rather than mistyping it.
    if (containsBoolType(type)) return kPassedOn;
    Type function{std::string{kFunctionType}, {}};
    for (const auto &part : type.parts)
      function.arguments.push_back(signatureType(part));
    // Several answers are kept as one list, as an import's are.
    if (type.count == zigzag::vortex::abi::AnswerCount::Any) {
      function.name             = kSeveralFunctionType;
      function.arguments.back() = signatureType({.kind  = Kind::List,
                                                 .name  = {},
                                                 .parts = {type.parts.back()},
                                                 .count = {}});
    }
    return function;
  }
  default:
    return kPassedOn;
  }
}

zigzag::vortex::abi::SignatureType publishedType(const Type &type) {
  using zigzag::vortex::abi::SignatureType;
  using Kind = SignatureType::Kind;
  if (type.name == "Int") return {.kind = Kind::Int, .name = {}, .parts = {}};
  if (type.name == "Float")
    return {.kind = Kind::Float, .name = {}, .parts = {}};
  if (type.name == "Str") return {.kind = Kind::Str, .name = {}, .parts = {}};
  if (type.name == "List" && type.arguments.size() == 1)
    return {.kind  = Kind::List,
            .name  = {},
            .parts = {publishedType(type.arguments.front())}};
  if (isFunctionType(type)) {
    SignatureType function{
        .kind = Kind::Function, .name = {}, .parts = {}, .count = {}};
    for (const auto &part : type.arguments)
      function.parts.push_back(publishedType(part));
    if (type.name == kSeveralFunctionType) {
      function.count = zigzag::vortex::abi::AnswerCount::Any;
      if (auto &answer = function.parts.back(); answer.kind == Kind::List)
        answer = SignatureType{answer.parts.front()};
    }
    return function;
  }
  return {};
}

bool callsLazily(const zigzag::vortex::VortexCore &core,
                 const zigzag::vortex::abi::ImportTarget &target) {
  using Kind = zigzag::vortex::abi::SignatureType::Kind;
  if (!target.link.lazyAnswers) return false;
  if (!target.signature) return true;
  const auto takes = [](this const auto &self, const auto &type) -> bool {
    switch (type.kind) {
    case Kind::Function:
    case Kind::Named:
    case Kind::Tuple:
      return false;
    case Kind::List:
      return self(type.parts.front());
    default:
      return true;
    }
  };
  for (const auto &parameter : target.signature->parameters)
    if (!takes(parameter.type)) return false;
  const auto answer = signatureType(target.signature->answer);
  return (answer != kPassedOn && !isFunctionType(answer)) ||
         foreignSignature(core, target).sameAs.has_value();
}

} // namespace xanadu::vagent
