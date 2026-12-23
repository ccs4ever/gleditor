#include "image_spawn.hpp"

#include "../relocation_marks.hpp"
#include "../vortex/module_identity.hpp"
#include "../vortex/worker_context.hpp"
#include "meta.hpp"
#include "module.hpp"
#include "records.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace xanadu::vagent {

namespace {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::noCell;

/// The promoted twin of @p root: base cells map to themselves (promote
/// never mints them), ephemeral roots must appear in Promoted's parallel
/// vectors or the image cannot name its own root on the fold.
[[nodiscard]] CellRef twinOfRoot(const zigzag::Promoted &promoted,
                                 const CellRef root) {
  if (!zigzag::isEphemeral(root)) return root;
  for (std::size_t i = 0; i < promoted.arena.size(); ++i)
    if (promoted.arena[i] == root) return promoted.cells[i];
  return noCell;
}

} // namespace

ImageSpawner::ImageSpawner(xanadu::Store &store,
                           mesh::MeshActorRuntime &runtime,
                           const xanadu::identity::Fingerprint &identity,
                           std::size_t cacheLimit)
    : store_(store), runtime_(runtime), identity_(identity),
      cacheLimit_(cacheLimit) {}

std::size_t ImageSpawner::cachedImageCount() const noexcept {
  return cache_.size();
}

std::shared_ptr<const zigzag::Manifold>
ImageSpawner::cachedFold(const xanadu::MicroversionId &version) {
  const std::string key = version.str();
  if (const auto it = cache_.find(key); it != cache_.end()) {
    it->second.second = ++cacheTick_;
    return it->second.first;
  }
  auto fold   = store_.rebuildManifold(version);
  auto shared = std::make_shared<const zigzag::Manifold>(std::move(fold));
  cache_.emplace(key, std::pair{shared, ++cacheTick_});
  // Bounded LRU by last-touch tick: evict the oldest entry past the
  // limit. Actors hold their own shared_ptr, so eviction never dangles
  // a live child's base — it only releases the cache's claim.
  while (cache_.size() > cacheLimit_) {
    auto oldest = cache_.begin();
    for (auto it = cache_.begin(); it != cache_.end(); ++it)
      if (it->second.second < oldest->second.second) oldest = it;
    cache_.erase(oldest);
  }
  return shared;
}

std::expected<mesh::ActorPid, mesh::ActorError>
ImageSpawner::admit(const std::string &programRef,
                    const std::shared_ptr<const zigzag::Manifold> &fold,
                    const mesh::ActorGrant &parentGrant,
                    const mesh::ActorPid &parentPid,
                    std::string_view requestId) {
  if (!parentGrant.mayPromote) {
    // Promotion is an explicit capability, not a spawn side effect —
    // the check runs before admit so a refused grant never reaches the
    // authorizer or the wire-shaped request.
    return std::unexpected(mesh::ActorError::NotAuthorized);
  }
  mesh::ActorMessage request;
  request.type          = xanadu::identity::MessageType::ActorSpawn;
  request.requestId     = std::string{requestId};
  request.source        = parentPid;
  request.programRef    = programRef;
  request.hashcashStamp = "local";
  request.capability    = "local";
  return runtime_.spawnImage(
      identity_, request, std::chrono::system_clock::now(),
      mesh::ActorLineage{fold.get(), &store_, fold}, &parentPid);
}

std::expected<mesh::ActorPid, mesh::ActorError> ImageSpawner::spawnCell(
    zigzag::vortex::WorkerContext &parentCtx, const CellRef root,
    const CellRef agent, const mesh::ActorGrant &parentGrant,
    const mesh::ActorPid &parentPid, std::string_view requestId) {
  auto &arena = parentCtx.arena;
  if (root == noCell || !arena.contains(root)) {
    return std::unexpected(mesh::ActorError::InvalidMessage);
  }
  if (!parentGrant.mayPromote) {
    return std::unexpected(mesh::ActorError::NotAuthorized);
  }
  // §7.2's bounded well-formedness walk is the image gate: binds mint
  // against the image root with the parent's member as agent — the same
  // harness shape executor turns mint per turn.
  auto binds = mintMetaBindSet(arena, parentCtx.core, root, agent);
  if (!binds) {
    return std::unexpected(mesh::ActorError::InvalidMessage);
  }
  MetaRuntime meta(parentCtx.core, parentCtx.vm, *binds);
  // §7.2's bounded well-formedness walk is the image gate — but it runs
  // per op graph, and the band root is a record structure, never an op
  // cell. The imageRecord's "ops" enumeration names every compiled op
  // by arena position (the same enumeration seedProgramImage restates
  // after promote); each one gets the walk. An image carrying no
  // enumeration has no executable content to refuse on.
  // The image record rides the root's keyed records by reference, and it
  // names its op enumeration along d.image-ops: a +d.step rank of
  // reference cells (registerProgramImage reads the same shape).
  auto &core = parentCtx.core;
  // The record sits on the module's declaration table (lowerProgram files
  // it there); an image the runtime seeded may carry it on the root.
  auto rec = varsRecord(arena, core, root, "imageRecord", false);
  if (!rec && agent != noCell)
    if (const auto table = agentDeclarations(arena, core, agent))
      rec = varsRecord(arena, core, *table, "imageRecord", false);
  if (rec) {
    if (const auto value =
            arena.linked(*rec, core.dims().values, zigzag::DimVector::POS)) {
      const CellRef record = arena.handleTarget(*value).value_or(*value);
      const auto opsDim    = core.findDimension(imageOpsDimensionName);
      const auto opsRecord =
          opsDim ? arena.linked(record, *opsDim, zigzag::DimVector::POS)
                 : std::nullopt;
      const auto opsHead = opsRecord
                               ? arena.linked(*opsRecord, core.dims().values,
                                              zigzag::DimVector::POS)
                               : std::nullopt;
      if (opsHead) {
        for (const auto member :
             zigzag::rankAfter(arena, *opsHead, core.dims().step)) {
          const auto op = arena.handleTarget(member);
          if (!op || !arena.contains(*op)) {
            // An ops enumeration naming nothing, or a dead cell, is a
            // corrupt image, not a skippable entry.
            return std::unexpected(mesh::ActorError::InvalidMessage);
          }
          // The enumeration mixes run entries with handlers and clause
          // bodies, and nothing here classifies which is which — so the
          // walk takes the not-run-reachable option: decoding, wing
          // arities, control targets, and the pure-kind set still gate,
          // while the Return-tail rule stays with the per-head checks
          // genesis runs on kind-registered entries.
          const auto report =
              meta.validate(*op, MetaValidateOptions{.runReachable = false,
                                                     .expectPure   = false});
          if (!report.ok) {
            return std::unexpected(mesh::ActorError::InvalidMessage);
          }
        }
      }
    }
  }
  // d.dims leads extraRoots (R12's fiat reads it off the band's first
  // positions). Operand slots, scope arms and image-record ops are
  // reference cells no marker vouches for: promote is told, so it follows
  // each to what it names (the same vouching seedProgramImage does).
  std::vector<CellRef> extra;
  if (const auto dimsDim =
          findDimensionByName(arena, "d.dims", &parentCtx.core))
    extra.push_back(*dimsDim);
  const auto slots = zigzag::vortex::abi::collectVouchList(arena, root, extra);
  const auto promoted = zigzag::promote(
      store_, store_.latest(), arena, root,
      zigzag::PromotionBudget{.relocatedHandles = slots}, extra);
  if (!promoted) {
    return std::unexpected(mesh::ActorError::ExecutionFailed);
  }
  const auto version     = promoted->version;
  const CellRef twinRoot = twinOfRoot(*promoted, root);
  if (twinRoot == noCell) {
    return std::unexpected(mesh::ActorError::ExecutionFailed);
  }
  const auto fold = cachedFold(version);
  return admit(std::string{kImageProgramRefPrefix} + version.str() + ":" +
                   std::to_string(twinRoot),
               fold, parentGrant, parentPid, requestId);
}

std::expected<mesh::ActorPid, mesh::ActorError> ImageSpawner::spawnVersion(
    std::string_view version, const mesh::ActorGrant &parentGrant,
    const mesh::ActorPid &parentPid, std::string_view requestId) {
  // Capability before fold: a refused grant must not populate the cache
  // — the version is sealed already, so nothing was spent getting here,
  // but the LRU slot is still a resource the parent did not license.
  if (!parentGrant.mayPromote) {
    return std::unexpected(mesh::ActorError::NotAuthorized);
  }
  xanadu::MicroversionId parsed;
  try {
    parsed = xanadu::MicroversionId::parse(version);
  } catch (...) {
    return std::unexpected(mesh::ActorError::InvalidMessage);
  }
  const auto versions = store_.allVersions();
  if (parsed.isZero() ||
      std::ranges::find(versions, parsed) == versions.end()) {
    // An image root that names no sealed version is the string arm the
    // boundary exists to refuse — arbitrary text never reaches promote.
    return std::unexpected(mesh::ActorError::InvalidMessage);
  }
  const auto fold = cachedFold(parsed);
  return admit(std::string{kImageProgramRefPrefix} + parsed.str(), fold,
               parentGrant, parentPid, requestId);
}

} // namespace xanadu::vagent
