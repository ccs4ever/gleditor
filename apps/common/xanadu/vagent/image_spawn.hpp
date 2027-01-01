#ifndef COMMON_XANADU_VAGENT_IMAGE_SPAWN_HPP
#define COMMON_XANADU_VAGENT_IMAGE_SPAWN_HPP

// Track 4D (design/vagent-harmonization-and-missing-features-implementation-
// plan.md §4D): `spawn image(root)` — dynamic image spawning. Two root
// shapes, one admit path:
//
//   - an in-arena `Cell` graph root: validated through MetaRuntime,
//     sealed through the generic P39 sequence (harvest relocation
//     targets → native zigzag::promote → restateMarkedSlots), folded
//     back through rebuildManifold, and cached under the resulting
//     MicroversionId;
//   - a `MicroVersion` name: resolved straight off the bound store —
//     the immutable version IS the image, no promote needed.
//
// Both arms end at MeshActorRuntime::spawnImage with the cached fold as
// the child's lineage base (shared ownership, so LRU eviction cannot
// dangle a live actor) and the bound Store as its span reader. The
// child's grant attenuates to the parent's remaining budget inside the
// runtime; the parent's `mayPromote` capability is checked here before
// any promote runs, keeping promotion an explicit grant, not a side
// effect of spawning.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "common/xanadu/identity/identity_layout.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/mesh_actor.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace xanadu::vagent {

namespace mesh = zigzag::vortex::mesh;

/// The programRef marker an image-spawned incarnation carries — the
/// genesis hook parses the version (and, for Cell-arm spawns, the
/// promoted root twin) out of it to bind the image's own records.
inline constexpr std::string_view kImageProgramRefPrefix = "vagent-image:@";

/// Default bound on cached image folds. A fold is a whole-store
/// rebuild — large — so the cache counts entries, not bytes; the bound
/// is configurable through the ctor and documented here rather than
/// hidden in the eviction loop.
inline constexpr std::size_t kDefaultImageCacheLimit = 8;

class ImageSpawner {
public:
  /// @p store is the bound store image versions seal into and resolve
  /// from — non-owning, it must outlive the spawner (and every spawned
  /// child's reader binding, which is why children hold the Store, not
  /// a copy). @p identity is the node fingerprint spawn requests
  /// authorize under — the same value the runtime's trustNode installed.
  ImageSpawner(xanadu::Store &store, mesh::MeshActorRuntime &runtime,
               const xanadu::identity::Fingerprint &identity,
               std::size_t cacheLimit = kDefaultImageCacheLimit);

  /// `spawn image(cell)`: validate @p root as an image, seal it into
  /// the store, fold the resulting version, and spawn the child over
  /// the cached fold. @p agent is the parent's member cell — the
  /// validate bind set's agent root and the child's $parent material.
  /// @p parentGrant is the parent's issued grant: `mayPromote` must be
  /// set or the call refuses before promote runs. @p parentPid is both
  /// the request's source and the runtime's budget-attenuation parent.
  [[nodiscard]] std::expected<mesh::ActorPid, mesh::ActorError>
  spawnCell(zigzag::vortex::WorkerContext &parentCtx, zigzag::CellRef root,
            zigzag::CellRef agent, const mesh::ActorGrant &parentGrant,
            const mesh::ActorPid &parentPid, std::string_view requestId);

  /// `spawn image(version)`: resolve the immutable @p version straight
  /// off the bound store — membership-checked — and spawn over its
  /// fold. No validate, no promote: the version is already sealed.
  [[nodiscard]] std::expected<mesh::ActorPid, mesh::ActorError>
  spawnVersion(std::string_view version, const mesh::ActorGrant &parentGrant,
               const mesh::ActorPid &parentPid, std::string_view requestId);

  /// Eviction is observable for tests: the number of folds the cache
  /// currently holds shared ownership of.
  [[nodiscard]] std::size_t cachedImageCount() const noexcept;

private:
  /// The bounded LRU: version string → (fold, last-touch tick). A hit
  /// refreshes the tick; inserts evict the oldest entry past the limit.
  /// Evicted folds stay alive through actors' `ownedBase` shares.
  [[nodiscard]] std::shared_ptr<const zigzag::Manifold>
  cachedFold(const xanadu::MicroversionId &version);

  /// Shared admit tail: build the ActorSpawn request and hand the fold
  /// to MeshActorRuntime::spawnImage with the parent pid attached.
  [[nodiscard]] std::expected<mesh::ActorPid, mesh::ActorError>
  admit(const std::string &programRef,
        const std::shared_ptr<const zigzag::Manifold> &fold,
        const mesh::ActorGrant &parentGrant, const mesh::ActorPid &parentPid,
        std::string_view requestId);

  xanadu::Store &store_;
  mesh::MeshActorRuntime &runtime_;
  const xanadu::identity::Fingerprint identity_;
  std::size_t cacheLimit_;
  std::uint64_t cacheTick_{0};
  std::map<std::string,
           std::pair<std::shared_ptr<const zigzag::Manifold>, std::uint64_t>>
      cache_;
};

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_IMAGE_SPAWN_HPP
