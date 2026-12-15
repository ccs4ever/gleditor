#include "common/xanadu/vortex/module_target.hpp"

#include <algorithm>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#include "common/xanadu/vortex/module_sandbox.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {

namespace {

[[nodiscard]] Fault declarationFault(std::string message) {
  return malformed(RefusalReason::MalformedDescriptor, std::move(message));
}

[[nodiscard]] std::string_view kindName(const SymbolKind kind) noexcept {
  switch (kind) {
  case SymbolKind::GraphEntry:
    return "GraphEntry";
  case SymbolKind::Routine:
    return "Routine";
  case SymbolKind::HostRoutine:
    return "HostRoutine";
  case SymbolKind::ClosureTemplate:
    return "ClosureTemplate";
  case SymbolKind::Fragment:
    return "Fragment";
  case SymbolKind::Generator:
    return "Generator";
  case SymbolKind::PredicateSet:
    return "PredicateSet";
  case SymbolKind::View:
    return "View";
  case SymbolKind::Data:
    return "Data";
  case SymbolKind::Initializer:
    return "Initializer";
  }
  return "an unknown kind";
}

[[nodiscard]] std::string listOf(const std::span<const SymbolKind> kinds) {
  std::string out;
  for (const SymbolKind kind : kinds) {
    if (!out.empty()) out += ", ";
    out += kindName(kind);
  }
  return out;
}

/// An id is a non-empty string, and one id is declared once.
[[nodiscard]] std::optional<Fault>
badIds(const std::span<const std::string> ids, const std::string &path) {
  if (ids.empty())
    return declarationFault("the target declaration of " + path +
                            " names no target");
  std::unordered_set<std::string_view> seen;
  for (const std::string &id : ids) {
    if (id.empty())
      return declarationFault("the target declaration of " + path +
                              " holds an empty target id");
    if (!seen.insert(id).second)
      return declarationFault("the target declaration of " + path + " names " +
                              id + " twice");
  }
  return std::nullopt;
}

[[nodiscard]] Fault unavailable(const std::span<const std::string> declared,
                                const std::vector<std::string> &available,
                                const std::string &path) {
  TargetDetail detail{.declared  = {declared.begin(), declared.end()},
                      .available = available};
  std::ranges::sort(detail.declared);
  std::string message =
      path + " is written only for targets this runtime does not implement (";
  for (std::size_t i = 0; i < detail.declared.size(); ++i)
    message += (i == 0 ? "" : ", ") + detail.declared[i];
  message += "); it implements ";
  if (available.empty()) message += "none";
  for (std::size_t i = 0; i < available.size(); ++i)
    message += (i == 0 ? "" : ", ") + available[i];
  return Fault{.kind    = FaultKind::Unsupported,
               .detail  = std::move(detail),
               .message = std::move(message)};
}

} // namespace

TargetInfo vmTarget() {
  return {.id = std::string{kVmTarget}, .opcodes = OpcodeProfile::Full};
}

TargetInfo meshSealedTarget() {
  return {.id      = std::string{kMeshSealedTarget},
          .opcodes = OpcodeProfile::Sealed,
          .kinds   = {SymbolKind::GraphEntry}};
}

void TargetRegistry::enable(TargetInfo target) {
  if (target.id.empty())
    throw std::invalid_argument("a target id is not empty");
  const std::scoped_lock lock{mutex_};
  const auto same = std::ranges::find(targets_, target.id, &TargetInfo::id);
  if (same != targets_.end())
    *same = std::move(target);
  else
    targets_.push_back(std::move(target));
}

std::optional<TargetInfo>
TargetRegistry::find(const std::string_view id) const {
  const std::scoped_lock lock{mutex_};
  const auto found = std::ranges::find(targets_, id, &TargetInfo::id);
  if (found == targets_.end()) return std::nullopt;
  return *found;
}

bool TargetRegistry::has(const std::string_view id) const {
  const std::scoped_lock lock{mutex_};
  return std::ranges::any_of(
      targets_, [&](const auto &target) { return target.id == id; });
}

std::vector<std::string> TargetRegistry::ids() const {
  const std::scoped_lock lock{mutex_};
  std::vector<std::string> out;
  out.reserve(targets_.size());
  for (const auto &target : targets_) out.push_back(target.id);
  std::ranges::sort(out);
  return out;
}

void installBuiltInTargets(TargetRegistry &targets) {
  for (auto target : {vmTarget(), meshSealedTarget()})
    if (!targets.has(target.id)) targets.enable(std::move(target));
}

Result<void> declareTargets(ModuleBuilder &builder, VortexCore &source,
                            const std::span<const std::string> ids) {
  if (auto refusal = badIds(ids, "the module"))
    return std::unexpected(std::move(*refusal));
  auto &arena = source.arena();
  std::optional<CellRef> previous;
  CellRef root{noCell};
  for (const std::string &id : ids) {
    const CellRef record = arena.makeCell(id);
    if (previous)
      zigzag::expectWritten(
          arena.link(*previous, source.dims().step, DimVector::POS, record));
    else
      root = record;
    previous = record;
  }
  return builder.addPayload({.namespaceId = std::string{kTargetsExtension},
                             .version     = kTargetsPayloadVersion,
                             .required    = true,
                             .root        = root,
                             .opaque      = std::nullopt});
}

Result<std::vector<std::string>>
readTargetIds(const ArenaManifold &arena, const DimRef step, const CellRef root,
              const std::uint32_t version, const bool required,
              const std::string &path) {
  if (version != kTargetsPayloadVersion)
    return std::unexpected(declarationFault(
        "the target declaration of " + path + " is version " +
        std::to_string(version) + ", and this runtime reads version " +
        std::to_string(kTargetsPayloadVersion)));
  // An optional block is dropped by a runtime that does not know it, which
  // would load the module as if it had declared nothing.
  if (!required)
    return std::unexpected(declarationFault("the target declaration of " +
                                            path + " is not marked required"));
  std::vector<std::string> ids{arena.textOf(root)};
  for (const CellRef record : zigzag::rankAfter(arena, root, step))
    ids.push_back(arena.textOf(record));
  if (auto refusal = badIds(ids, path))
    return std::unexpected(std::move(*refusal));
  return ids;
}

Result<std::vector<std::string>>
declaredTargets(const ArenaManifold &arena, const DimRef step,
                const std::span<const PayloadBlock> blocks,
                const std::string &path) {
  for (const PayloadBlock &block : blocks)
    if (block.namespaceId == kTargetsExtension)
      return readTargetIds(arena, step, block.root, block.version,
                           block.required, path);
  return std::vector<std::string>{};
}

std::optional<Fault> checkTargets(const TargetRegistry &targets,
                                  const ExtensionRegistry &extensions,
                                  const TargetSubject &subject,
                                  const RowLookup &lookup) {
  if (subject.declared.empty()) return std::nullopt;
  std::vector<TargetInfo> implemented;
  for (const std::string &id : subject.declared)
    if (auto target = targets.find(id))
      implemented.push_back(std::move(*target));
  if (implemented.empty())
    return unavailable(subject.declared, targets.ids(), subject.path);

  SandboxProfile profile;
  for (const ServiceRequirement &service : subject.services)
    if (service.required) profile.services.push_back(service.service);
  for (const TargetInfo &target : implemented) {
    if (!target.kinds.empty())
      for (const TargetExport &exported : subject.exports) {
        if (std::ranges::find(target.kinds, exported.kind) !=
            target.kinds.end())
          continue;
        return declarationFault(
            "target " + target.id + ": export " + exported.name + " of " +
            subject.path + " is a " + std::string{kindName(exported.kind)} +
            ", and the target holds only " + listOf(target.kinds));
      }
    profile.opcodes = target.opcodes;
    auto reached    = checkOpcodeProfile(subject.ops, subject.path, profile,
                                         extensions, lookup);
    if (!reached) {
      // The sandbox's refusal names the module, the op and the row; the target
      // refuses the module's claim, so it is a malformed descriptor that keeps
      // the sandbox's own fault as its cause.
      auto cause = std::make_shared<const Fault>(std::move(reached.error()));
      Fault refusal =
          declarationFault("target " + target.id + ": " + cause->message);
      refusal.cause = std::move(cause);
      return refusal;
    }
  }
  return std::nullopt;
}

} // namespace zigzag::vortex::abi
