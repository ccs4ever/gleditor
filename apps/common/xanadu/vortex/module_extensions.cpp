#include "common/xanadu/vortex/module_extensions.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex::abi {

void ExtensionRegistry::enable(std::string id) {
  if (id.empty()) throw std::invalid_argument("an extension id is not empty");
  const std::scoped_lock lock{mutex_};
  ids_.insert(std::move(id));
}

bool ExtensionRegistry::has(const std::string_view id) const {
  const std::scoped_lock lock{mutex_};
  return ids_.contains(id);
}

Fault unsupportedExtension(std::string id, const std::string &message) {
  return Fault{.kind    = FaultKind::Unsupported,
               .detail  = ExtensionDetail{std::move(id)},
               .message = message};
}

std::optional<Fault> checkAbiRange(const AbiVersion &module,
                                   const std::string &path,
                                   const AbiVersion &have) {
  if (module.major == have.major && module.minor <= have.minor)
    return std::nullopt;
  return Fault{.kind    = FaultKind::Unsupported,
               .detail  = AbiDetail{.required = module, .have = have},
               .message = path + " asks for ABI " +
                          std::to_string(module.major) + "." +
                          std::to_string(module.minor) +
                          ", and this runtime accepts major " +
                          std::to_string(have.major) + " up to minor " +
                          std::to_string(have.minor)};
}

std::optional<Fault>
checkExtensions(const std::span<const ExtensionRequirement> listed,
                const std::string &path, const ExtensionRegistry &registry) {
  for (const auto &extension : listed)
    if (extension.required && !registry.has(extension.id))
      return unsupportedExtension(extension.id,
                                  path + " requires extension " + extension.id +
                                      ", which this runtime has not enabled");
  return std::nullopt;
}

OpRow opRowOf(const VortexCore &core, const CellRef op) {
  OpRow row{.op = op, .ordinal = core.arena().asInt64(op), .service = {}};
  if (row.ordinal != static_cast<std::int64_t>(OpcodeKind::HostRequest))
    return row;
  const auto operands = core.inputsOf(op);
  if (operands.empty()) return row;
  const auto name = core.render(operands.front());
  if (const auto *text = name ? std::get_if<std::string>(&*name) : nullptr)
    row.service = std::string{kHostServicePrefix} + *text;
  return row;
}

const OpcodeInfo *tableRow(const std::int64_t ordinal) {
  if (const auto kind = opcodeKindAt(ordinal)) return &opcodeInfo(*kind);
  return nullptr;
}

std::optional<Fault>
checkOpcodeRows(const std::span<const OpRow> ops, const std::string &path,
                const std::span<const ExtensionRequirement> extensions,
                const std::span<const ServiceRequirement> services,
                const RowLookup &lookup) {
  const auto listsExtension = [&](const std::string_view id) {
    return std::ranges::any_of(extensions, [&](const auto &listed) {
      return listed.required && listed.id == id;
    });
  };
  const auto listsService = [&](const std::string_view id) {
    return std::ranges::any_of(services, [&](const auto &listed) {
      return listed.required && listed.service == id;
    });
  };
  for (const OpRow &op : ops) {
    const OpcodeInfo *row = op.ordinal ? lookup(*op.ordinal) : nullptr;
    if (row == nullptr)
      return malformed(RefusalReason::MalformedDescriptor,
                       "op " + std::to_string(op.op) + " of " + path +
                           " holds no opcode ordinal of the runtime's table");
    const bool needsExtension =
        !row->extension.empty() && !listsExtension(row->extension);
    const bool needsService =
        !row->requiresService.empty() && !listsService(row->requiresService);
    if (!needsExtension && !needsService) continue;
    // Built only on refusal: a module holds thousands of ops.
    const std::string held = "op " + std::to_string(op.op) + " of " + path +
                             " is the opcode " + std::string{row->identifier} +
                             " (ordinal " + std::to_string(*op.ordinal) + ")";
    return malformed(RefusalReason::MalformedDescriptor,
                     needsExtension
                         ? held + ", which needs extension " +
                               std::string{row->extension} +
                               ", and the module does not require it"
                         : held + ", which reaches service " +
                               std::string{row->requiresService} +
                               ", and the module does not require it");
  }
  return std::nullopt;
}

} // namespace zigzag::vortex::abi
