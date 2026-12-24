/**
 * @file native_stack.hpp
 * @brief The native stack the engine's recursive code is made to run on, and
 *        the share of it a settings row may let one recursion spend
 *        (design/projects/limits-as-settings.md §3.5, card L4).
 *
 * Standard library only. A row whose value is a depth that the code reaches by
 * native recursion has a `max`, because a value past what the stack holds is
 * a crash, not a refusal. The `max` is derived here: the budget divided by
 * the bytes one level costs, measured at `-O3` in the worst frame that
 * `tests/xuzz/native_stack_limits_test.cpp` can build. The budget is half the
 * smallest stack the code runs on, so the frames below the recursion (the
 * thread's entry, the caller, a logger, an exception being thrown) and a
 * build that spends more per frame than `-O3` both have the other half.
 */
#ifndef COMMON_XANADU_NATIVE_STACK_HPP
#define COMMON_XANADU_NATIVE_STACK_HPP

#include <cstddef>
#include <cstdint>

namespace xanadu {

/// The smallest stack any thread that runs engine recursion has. It is the
/// main thread's on Linux, macOS and Android (8 MiB), the Windows link line's
/// (`--stack`, `packaging/windows/build-msys2.sh`) and, for a thread the
/// engine starts, the size it asks for (`stack_thread.hpp`): a platform's own
/// secondary-thread default is smaller (512 KiB on macOS, 1 MiB on Android
/// and Windows, 128 KiB on musl).
inline constexpr std::size_t kNativeStackBytes = std::size_t{8} * 1024 * 1024;

/// How many times the measured use a stack must hold: the budget is the stack
/// divided by this.
inline constexpr std::size_t kNativeStackMargin = 2;

/// The most one recursion that a row bounds may touch.
inline constexpr std::size_t kNativeStackBudgetBytes =
    kNativeStackBytes / kNativeStackMargin;

} // namespace xanadu

#endif // COMMON_XANADU_NATIVE_STACK_HPP
