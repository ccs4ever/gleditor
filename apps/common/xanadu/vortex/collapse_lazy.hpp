/**
 * @file collapse_lazy.hpp
 * @brief A finished lazy value made the value it came to, before it leaves the
 *        arena (ext.lazy, extensions §18.9).
 */
#ifndef COMMON_XANADU_VORTEX_COLLAPSE_LAZY_HPP
#define COMMON_XANADU_VORTEX_COLLAPSE_LAZY_HPP

#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

/// Makes @p cell, a finished lazy value, the value it came to: a scalar takes
/// the cell over, and any other value is bound to it as to a variable, so its
/// place in a term stays. Its `+d.thunk` edge goes, and with it the memo, so a
/// copy of the graph carries neither, and a reader needs to know nothing of
/// lazy values.
///
/// Nothing runs. False, and nothing is written, for any other cell: one that is
/// not evaluated, one that came to no cell or to several, or one that is no
/// lazy value. For an arena whose program has ended.
bool collapseLazy(VortexVM &vm, CellRef cell);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_COLLAPSE_LAZY_HPP
