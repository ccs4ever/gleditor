/**
 * @file stdlib_compat.hpp
 * @brief C++20/23 library pieces some standard libraries still lack: native
 *        where the library has them, a small stand-in where it does not.
 *
 * Apple's libc++ (and LLVM's own, as of LLVM 23) has neither
 * std::atomic<std::shared_ptr<T>> nor, in Xcode's copy, views::enumerate or
 * views::adjacent, and it refuses std::from_chars into a long double. Each
 * is chosen by its feature-test macro, or by asking whether the standard one
 * compiles, so libstdc++ and any libc++ that catches up use the standard one.
 */
#ifndef GLEDITOR_STDLIB_COMPAT_HPP
#define GLEDITOR_STDLIB_COMPAT_HPP

#include <atomic>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <limits>
#include <memory>
#include <mutex>
#include <ranges>
#include <string>
#include <system_error>
#include <utility>
#include <version>

#if !defined(_WIN32)
#include <locale.h> // newlocale, locale_t
#include <stdlib.h> // strtold_l
#if defined(__APPLE__)
#include <xlocale.h> // strtold_l
#endif
#endif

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

#if defined(__cpp_lib_ranges_zip) && __cpp_lib_ranges_zip >= 202110L
inline constexpr auto pairwise = std::views::adjacent<2>;
#else
/// views::adjacent<2> as zip(r, drop(r, 1)): each element is a tuple of
/// references to an element and the one after it. Walks the range twice, so
/// it asks for a forward range, as adjacent does.
struct Pairwise {
  template <std::ranges::viewable_range R>
    requires std::ranges::forward_range<R>
  [[nodiscard]] constexpr auto operator()(R &&range) const {
    auto all = std::views::all(std::forward<R>(range));
    return std::views::zip(all, all | std::views::drop(1));
  }
  template <std::ranges::viewable_range R>
    requires std::ranges::forward_range<R>
  [[nodiscard]] friend constexpr auto operator|(R &&range,
                                                const Pairwise &self) {
    return self(std::forward<R>(range));
  }
};
inline constexpr Pairwise pairwise{};
#endif

} // namespace views

#if !defined(_WIN32)
namespace detail {

/// strtold in the C locale, for a library whose from_chars does not take
/// this floating type. from_chars refuses leading whitespace, a leading '+'
/// and, in its general format, a hex prefix; strtold takes all three, so they
/// are dealt with first, to give the answer from_chars would.
template <std::floating_point T>
std::from_chars_result fromCharsByStrtold(const char *first, const char *last,
                                          T &value) {
  static const locale_t cLocale = ::newlocale(LC_ALL_MASK, "C", nullptr);
  const char *digits            = first;
  if (digits != last && *digits == '-') ++digits;
  if (digits == last || *digits == '+' ||
      std::isspace(static_cast<unsigned char>(*digits)))
    return {first, std::errc::invalid_argument};
  std::string text(first, last); // strtold wants a terminated string
  if (last - digits >= 2 && digits[0] == '0' &&
      (digits[1] == 'x' || digits[1] == 'X'))
    text.resize(static_cast<std::size_t>(digits - first) + 1); // just the 0
  char *end                = nullptr;
  errno                    = 0;
  const long double parsed = ::strtold_l(text.c_str(), &end, cLocale);
  if (end == text.c_str()) return {first, std::errc::invalid_argument};
  const char *stop = first + (end - text.c_str());
  if (errno == ERANGE ||
      (std::isfinite(parsed) && // infinity and NaN are what was written
       (parsed > std::numeric_limits<T>::max() ||
        parsed < std::numeric_limits<T>::lowest())))
    return {stop, std::errc::result_out_of_range};
  value = static_cast<T>(parsed);
  return {stop, std::errc{}};
}

} // namespace detail
#endif

/// std::from_chars into a floating type, where the library has that
/// overload, and strtold in the C locale where it does not.
template <std::floating_point T>
std::from_chars_result from_chars(const char *first, const char *last,
                                  T &value) {
  if constexpr (requires { std::from_chars(first, last, value); }) {
    return std::from_chars(first, last, value);
  } else {
#if defined(_WIN32)
    static_assert(sizeof(T) == 0, "no from_chars for this floating type");
#else
    return detail::fromCharsByStrtold(first, last, value);
#endif
  }
}

} // namespace gleditor::compat

#endif // GLEDITOR_STDLIB_COMPAT_HPP
