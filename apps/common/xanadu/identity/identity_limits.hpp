/**
 * @file identity_limits.hpp
 * @brief The local resource bounds of the identity layer as
 *        `system://settings` rows, and the snapshot their readers consult
 *        (design/projects/limits-as-settings.md §1.9, card L7).
 *
 * Standard library only, so `identity_validation.hpp` and
 * `identity_network_controller.cpp` can include it and `limits.hpp` can
 * compose its tables.
 *
 * **What is not a row, and why.** The identity layer is consensus: two peers
 * must agree on what is valid, so a bound that decides validity is never a
 * per-user setting, whatever a user would like. Not rows: the clock-skew window
 * (`kMaxClockSkewSeconds`, 300 s), the attestation duration ceiling
 * (`kMaxAttestationDurationSeconds`, 365 days), the minimum voter age (30
 * days), the Hashcash difficulty (`kDefaultHashcashDifficulty`, and the
 * difficulty an entry must carry), the invoice lifetime
 * (`kInvoiceLifetimeSeconds`, which payer and issuer agree on), every field
 * width of `identity_layout.hpp` (RFC 5321 and wire sizes), the actor-message
 * field caps of `actor_wire.cpp` and the 64-hop Merkle path. A user who raised
 * the skew window would accept an attestation a peer with the default rejects.
 *
 * What is a row is local effort and local memory, which no other peer sees:
 * how many nonces this machine tries when it mints a stamp, and how many
 * actor messages it queues for a peer it cannot yet send to.
 *
 * Both are read where they are checked, so an edit applies at once.
 */
#ifndef COMMON_XANADU_IDENTITY_IDENTITY_LIMITS_HPP
#define COMMON_XANADU_IDENTITY_IDENTITY_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/live_limits.hpp"

namespace xanadu::identity {

/// The keys of the identity rows, each written once and used by both the row
/// and the refusal that names it.
namespace identity_key {
inline constexpr std::string_view hashcashIterations =
    "identity.hashcash.max_mint_iterations";
inline constexpr std::string_view queueMessages =
    "identity.actor_queue.max_messages";
inline constexpr std::string_view queuePerPeer =
    "identity.actor_queue.max_per_peer";
inline constexpr std::string_view queuePerTick =
    "identity.actor_queue.max_per_tick";
} // namespace identity_key

/// How many nonces minting one Hashcash stamp tries before it gives up.
struct HashcashLimits {
  std::uint64_t maxMintIterations{10'000'000};
  bool operator==(const HashcashLimits &) const = default;
};

/// The outgoing actor-message queue of the identity controller.
struct ActorQueueLimits {
  std::size_t maxMessages{1024};
  std::size_t maxPerPeer{128};
  std::size_t maxPerTick{16};
  bool operator==(const ActorQueueLimits &) const = default;
};

inline constexpr std::array kHashcashLimitRows{
    xanadu::limitRow<&HashcashLimits::maxMintIterations>(
        identity_key::hashcashIterations, "nonces",
        "nonces minting one Hashcash stamp tries before it gives up; the "
        "difficulty a stamp must meet is protocol and is not a setting",
        "a setting cannot exceed sixteen times the default; applies at the "
        "next stamp",
        xanadu::hostileBounds(10'000'000)),
};

inline constexpr std::array kActorQueueLimitRows{
    xanadu::limitRow<&ActorQueueLimits::maxMessages>(
        identity_key::queueMessages, "messages",
        "actor messages the controller queues for all peers together; a "
        "message past it is refused at once",
        "read at each send; a setting cannot exceed sixteen times the "
        "default",
        xanadu::hostileBounds(1024)),
    xanadu::limitRow<&ActorQueueLimits::maxPerPeer>(
        identity_key::queuePerPeer, "messages",
        "actor messages the controller queues for one peer; a message past "
        "it is refused at once",
        "read at each send; a setting cannot exceed sixteen times the "
        "default",
        xanadu::hostileBounds(128)),
    xanadu::limitRow<&ActorQueueLimits::maxPerTick>(
        identity_key::queuePerTick, "messages",
        "actor messages sent to one peer in one pump of the swarm",
        "read at each pump; a setting cannot exceed sixteen times the "
        "default",
        xanadu::hostileBounds(16)),
};

/// Every identity limit in force for the process.
struct IdentityLimits {
  HashcashLimits hashcash{};
  ActorQueueLimits actorQueue{};
  bool operator==(const IdentityLimits &) const = default;
};

/// The process-wide holder of the limits in force.
[[nodiscard]] inline xanadu::LiveLimits<IdentityLimits> &liveIdentityLimits() {
  static xanadu::LiveLimits<IdentityLimits> live;
  return live;
}
/// The limits in force now; read where a bound is checked.
[[nodiscard]] inline const IdentityLimits &identityLimits() noexcept {
  return liveIdentityLimits().get();
}
/// Replaces the limits in force. Thread-safe.
inline void setIdentityLimits(IdentityLimits limits) {
  liveIdentityLimits().publish(std::move(limits));
}

/// Puts @p limits in force and restores what was in force when it goes.
class ScopedIdentityLimits {
public:
  explicit ScopedIdentityLimits(IdentityLimits limits)
      : scope_(liveIdentityLimits(), std::move(limits)) {}

private:
  xanadu::ScopedLiveLimits<IdentityLimits> scope_;
};

} // namespace xanadu::identity

#endif // COMMON_XANADU_IDENTITY_IDENTITY_LIMITS_HPP
