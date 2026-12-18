/**
 * @file predicate_key.hpp
 * @brief The key a logic predicate is exported and looked up by.
 *
 * Its own header so the module ABI's consumer surface can name a predicate
 * export without pulling in the logic compiler, the VM, or the arena (design
 * vortex-module-abi.md §6.1, PR-18). Header-only for the same reason.
 */
#pragma once

#include <compare>
#include <cstddef>
#include <functional>
#include <string>

namespace zigzag::vortex::logic {

/// A predicate is identified by functor text and arity. The old solver ignored
/// arity; the compiled one cannot, because arity fixes the frame's ports.
struct PredicateKey {
  std::string name;
  std::size_t arity{};
  [[nodiscard]] bool operator==(const PredicateKey &) const  = default;
  [[nodiscard]] auto operator<=>(const PredicateKey &) const = default;
  /// "name/arity", for refusals and logs. Display only: nothing parses it.
  [[nodiscard]] std::string display() const {
    return name + "/" + std::to_string(arity);
  }
};

struct PredicateKeyHash {
  [[nodiscard]] std::size_t operator()(const PredicateKey &k) const noexcept {
    // 2^64 / golden ratio: the usual hash_combine mixer, so name and arity
    // hashes do not cancel when one is small.
    constexpr std::size_t kGoldenRatioMix = 0x9e3779b97f4a7c15ULL;
    constexpr unsigned kHashShift         = 6;
    const std::size_t nameHash            = std::hash<std::string>{}(k.name);
    return nameHash ^ (std::hash<std::size_t>{}(k.arity) + kGoldenRatioMix +
                       (nameHash << kHashShift));
  }
};

} // namespace zigzag::vortex::logic
