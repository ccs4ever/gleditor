/**
 * @file stdlib_compat.hpp
 * @brief C++20/23 library pieces some standard libraries still lack: native
 *        where the library has them, a small stand-in where it does not.
 *
 * Apple's libc++ (and LLVM's own, as of LLVM 23) has neither
 * std::atomic<std::shared_ptr<T>> nor, in Xcode's copy, views::enumerate.
 * Each is chosen by its feature-test macro, so libstdc++ and any libc++ that
 * catches up use the standard one.
 */
#ifndef GLEDITOR_STDLIB_COMPAT_HPP
#define GLEDITOR_STDLIB_COMPAT_HPP

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <ranges>
#include <utility>
#include <version>

namespace gleditor::compat {

#if defined(__cpp_lib_atomic_shared_ptr) &&                                    \
    __cpp_lib_atomic_shared_ptr >= 201711L
template <class T> using atomic_shared_ptr = std::atomic<std::shared_ptr<T>>;
#else
/// The load/store/exchange subset of std::atomic<std::shared_ptr<T>> this
/// code uses, behind a mutex. Not lock-free, which the standard one need not
/// be either; every use here swaps a snapshot a few times per second at most.
template <class T> class atomic_shared_ptr {
public:
  atomic_shared_ptr() noexcept = default;
  // NOLINTNEXTLINE(google-explicit-constructor): mirrors std::atomic.
  atomic_shared_ptr(std::shared_ptr<T> desired) noexcept
      : value_(std::move(desired)) {}
  atomic_shared_ptr(const atomic_shared_ptr &)            = delete;
  atomic_shared_ptr &operator=(const atomic_shared_ptr &) = delete;

  [[nodiscard]] std::shared_ptr<T>
  load(std::memory_order /*order*/ = std::memory_order_seq_cst) const {
    const std::scoped_lock lock(mutex_);
    return value_;
  }
  void store(std::shared_ptr<T> desired,
             std::memory_order /*order*/ = std::memory_order_seq_cst) {
    std::shared_ptr<T> old;
    {
      const std::scoped_lock lock(mutex_);
      old = std::exchange(value_, std::move(desired));
    }
    // `old` is released here, outside the lock: its destructor may run
    // arbitrary code.
  }
  std::shared_ptr<T>
  exchange(std::shared_ptr<T> desired,
           std::memory_order /*order*/ = std::memory_order_seq_cst) {
    const std::scoped_lock lock(mutex_);
    return std::exchange(value_, std::move(desired));
  }
  // NOLINTNEXTLINE(google-explicit-constructor): mirrors std::atomic.
  operator std::shared_ptr<T>() const { return load(); }

private:
  mutable std::mutex mutex_;
  std::shared_ptr<T> value_;
};
#endif

namespace views {

#if defined(__cpp_lib_ranges_enumerate) && __cpp_lib_ranges_enumerate >= 202302L
inline constexpr auto enumerate = std::views::enumerate;
#else
/// views::enumerate as zip(iota(0), r): each element is a tuple of its index
/// (the range's difference type, as the standard's) and a reference to it.
struct Enumerate {
  template <std::ranges::viewable_range R>
  [[nodiscard]] constexpr auto operator()(R &&range) const {
    using Index = std::ranges::range_difference_t<R>;
    return std::views::zip(std::views::iota(Index{0}), std::forward<R>(range));
  }
  template <std::ranges::viewable_range R>
  [[nodiscard]] friend constexpr auto operator|(R &&range,
                                                const Enumerate &self) {
    return self(std::forward<R>(range));
  }
};
inline constexpr Enumerate enumerate{};
#endif

} // namespace views
} // namespace gleditor::compat

#endif // GLEDITOR_STDLIB_COMPAT_HPP
