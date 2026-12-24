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

Type typeOf(const Scheme &scheme) {
  if (scheme.name == "Float") return Type{"Float", {}};
  if (scheme.name == "String") return Type{"Str", {}};
  if (scheme.name == "Bool") return Type{"Bool", {}};
  if (scheme.name == "List" && scheme.arguments.size() == 1)
    return Type{"List", {typeOf(scheme.arguments.front())}};
  return Type{"Int", {}};
}

} // namespace

ForeignSignature
foreignSignature(const zigzag::vortex::VortexCore &core,
                 const zigzag::vortex::abi::ImportTarget &target) {
  namespace abi = zigzag::vortex::abi;
  ForeignSignature out{
      .parameters = std::vector<Type>(target.link.maxFormals, Type{"Int", {}}),
      .result     = Type{"Int", {}}};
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
  for (Type &parameter : out.parameters) {
    if (at->name != "->" || at->arguments.size() != 2) return out;
    parameter = typeOf(at->arguments[0]);
    at        = &at->arguments[1];
  }
  out.result = typeOf(*at);
  constexpr std::array<std::string_view, 5> plain{"Int", "Float", "String",
                                                  "Bool", "List"};
  out.pure = std::ranges::contains(plain, at->name);
  return out;
}

} // namespace xanadu::vagent
