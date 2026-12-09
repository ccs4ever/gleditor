/**
 * @file held_closure_limits.hpp
 * @brief The default ceiling on one held closure's image, kept apart from the
 * image so settings and VQL limits can name it without the VM.
 */
#ifndef COMMON_XANADU_VORTEX_HELD_CLOSURE_LIMITS_HPP
#define COMMON_XANADU_VORTEX_HELD_CLOSURE_LIMITS_HPP

#include <cstddef>

namespace zigzag::vortex {

/// Most nodes (cells that are not captures) one image may hold, counting every
/// closure nested in it and a lens's put callback: one image, one limit. A
/// closure body is a few dozen cells; the bound is there so a pathological
/// graph refuses by name instead of walking the arena, and is a ceiling on one
/// closure, not on how many a session holds and not on how deep closures nest
/// (capture, assembly and destruction are iterative). It is the default of the
/// `vql.held_closure.max_nodes` setting; a host that has read the setting
/// hands its value to the engine (ShapeLimits::heldClosureNodes).
inline constexpr std::size_t defaultHeldClosureNodeLimit = 65'536;

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_HELD_CLOSURE_LIMITS_HPP
