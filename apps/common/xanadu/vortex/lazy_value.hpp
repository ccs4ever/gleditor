/**
 * @file lazy_value.hpp
 * @brief The shape of a lazy value, shared by every front end (ext.lazy,
 *        design/vortex-module-abi-extensions.md).
 *
 * A lazy value is a cell whose scalar is its state, with a `+d.thunk` edge.
 * While it is suspended or running the edge names the closure to run, which
 * takes no argument; once it is finished it names the memo. A cell with no
 * `+d.thunk` edge is an ordinary value, its own.
 *
 * The memo is a reference cell naming the value, and one more on `+d.step` for
 * each further cell of a value that is a stream; a value of no cells is an
 * absent cell. A closure with one captured cell is a memo too: VLACE makes one
 * for a function it exports, which is finished when it is built. The value is
 * never linked to directly, because a link evicts what the far end held, and
 * two lazy values may have the same value.
 *
 * Every one of these writes is an ordinary arena write, so backtracking past
 * a force takes its memo back with it and the next force runs the body again.
 */
#ifndef COMMON_XANADU_VORTEX_LAZY_VALUE_HPP
#define COMMON_XANADU_VORTEX_LAZY_VALUE_HPP

#include <cstdint>
#include <stdexcept>
#include <string_view>

#include "common/xanadu/zigzag/manifold.hpp"

namespace zigzag::vortex {

/// The dimension a lazy value names its code, or its memo, on.
inline constexpr std::string_view thunkDimensionName = "d.thunk";

/// The states. Zero first, so a fresh cell boxed from the constant 0 is
/// suspended without a write. A running value holds the epoch of the run that
/// started it, never below lazyFirstEpoch; one from another run is stale, and
/// reads as suspended. 1 is reserved.
inline constexpr std::int64_t lazySuspended  = 0;
inline constexpr std::int64_t lazyDone       = 2;
inline constexpr std::int64_t lazyFirstEpoch = 3;

/// What a failure inside a lazy body means to the op that forced it: the
/// second operand of Force and ForceDeep.
enum class LazyMode : std::int64_t {
  /// The forcing expression fails, as any expression does.
  Propagate = 0,
  /// A LazyFailed fault: the language has no failure (VLACE).
  Trap = 1,
};

/// Added to a LazyMode in the same operand, by a language whose variables hold
/// a value as a cell's own content (Vicon, VAgent), and so hold a term or a
/// lazy value as a reference to it. With lazyHeldOperand an operand that holds
/// such a reference stands for what it names; with lazyHeldResult the result is
/// written the same way: a scalar as itself, anything else as a reference. With
/// lazyKeep nothing is evaluated: the result is the operand as it is, a scalar
/// in a cell of its own, for a use the operand's cell does not outlive. It may
/// have several results, each given the value. With lazyHeldResult that is how
/// a frame opens the locals that ops write the content of: a frame's locals
/// start as registers that name no cell. With lazyNamesOrigin beside
/// lazyHeldResult, a scalar written as itself also names the cell it was in
/// (origin.hpp), as a value another language answered; one that a lazy value
/// came to does so anyway. Beside lazyKeep, the fresh cell of a scalar does.
inline constexpr std::int64_t lazyHeldOperand = 2;
inline constexpr std::int64_t lazyHeldResult  = 4;
inline constexpr std::int64_t lazyKeep        = 8;
inline constexpr std::int64_t lazyNamesOrigin = 16;

/// A cell that is a lazy value.
struct LazyCell {
  CellRef cell;       ///< the lazy cell itself, not a variable bound to it
  std::int64_t state; ///< its scalar
  CellRef code;       ///< what its +d.thunk names
  [[nodiscard]] bool done() const noexcept { return state == lazyDone; }
};

/// The body of a lazy value failed under a Force in Trap mode.
class LazyBodyFailed : public std::runtime_error {
public:
  LazyBodyFailed()
      : std::runtime_error(
            "a lazy value's body failed, and nothing here can backtrack "
            "over it") {}
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_LAZY_VALUE_HPP
