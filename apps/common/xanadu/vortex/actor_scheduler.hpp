/**
 * @file actor_scheduler.hpp
 * @brief The actor scheduler's default policy, below every reader: the mesh
 *        actor runtime uses it, and the settings table seeds a language's
 *        scheduling setting from it.
 *
 * Standard library only, so system_docs can include it.
 */
#ifndef COMMON_XANADU_VORTEX_ACTOR_SCHEDULER_HPP
#define COMMON_XANADU_VORTEX_ACTOR_SCHEDULER_HPP

#include <cstddef>

namespace zigzag::vortex::mesh {

/// Consecutive mailbox services before one queued local wake is forced
/// (ActorOptions::readyPerMessage).
inline constexpr std::size_t kDefaultReadyPerMessage = 4;

} // namespace zigzag::vortex::mesh

#endif // COMMON_XANADU_VORTEX_ACTOR_SCHEDULER_HPP
