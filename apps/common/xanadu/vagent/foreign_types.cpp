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

/// The type here of a value of type @p scheme, or @p otherwise for one an agent
/// has no type for.
Type typeOf(const Scheme &scheme, const Type &otherwise) {
  if (scheme.name == "Int" || scheme.name == "Bool")
    return Type{std::string{scheme.name}, {}};
  if (scheme.name == "Float") return Type{"Float", {}};
  if (scheme.name == "String") return Type{"Str", {}};
  if (scheme.name == "List" && scheme.arguments.size() == 1) {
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
  for (Type &parameter : out.parameters) {
    if (at->name != "->" || at->arguments.size() != 2) return out;
    const Scheme &type = at->arguments[0];
    variables.push_back(isVariable(type) ? type.name : std::string_view{});
    parameter = typeOf(type, kPassedOn);
    at        = &at->arguments[1];
  }
  out.result = typeOf(*at, Type{"Int", {}});
  if (isVariable(*at))
    if (const auto same = std::ranges::find(variables, at->name);
        same != variables.end())
      out.sameAs = static_cast<std::size_t>(same - variables.begin());
  constexpr std::array<std::string_view, 5> plain{"Int", "Float", "String",
                                                  "Bool", "List"};
  out.pure = std::ranges::contains(plain, at->name);
  return out;
}

Type signatureType(const zigzag::vortex::abi::SignatureType &type) {
  using Kind = zigzag::vortex::abi::SignatureType::Kind;
  switch (type.kind) {
  case Kind::Int:
    return Type{"Int", {}};
  case Kind::Float:
    return Type{"Float", {}};
  case Kind::Bool:
    return Type{"Bool", {}};
  case Kind::Str:
    return Type{"Str", {}};
  case Kind::List: {
    const auto element = signatureType(type.parts.front());
    return element == kPassedOn || element.name == "Bool"
               ? kPassedOn
               : Type{"List", {element}};
  }
  case Kind::Function: {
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
  if (type.name == "Bool") return {.kind = Kind::Bool, .name = {}, .parts = {}};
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
