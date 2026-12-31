/**
 * @file found.hpp
 * @brief What the language fuzzers and their readers found: the faults of each
 *        language, and what its design has that it does not.
 */
#ifndef TESTS_FUZZ_LANGUAGES_FOUND_HPP
#define TESTS_FUZZ_LANGUAGES_FOUND_HPP

#include "frame.hpp"

namespace xanadu::fuzz {

[[nodiscard]] std::span<const FoundFault> viconFound();
[[nodiscard]] std::span<const Missing> viconMissing();
[[nodiscard]] std::span<const FoundFault> vprologFound();
[[nodiscard]] std::span<const Missing> vprologMissing();
[[nodiscard]] std::span<const FoundFault> vlaceFound();
[[nodiscard]] std::span<const Missing> vlaceMissing();
[[nodiscard]] std::span<const FoundFault> vplFound();
[[nodiscard]] std::span<const Missing> vplMissing();
[[nodiscard]] std::span<const FoundFault> vqlFound();
[[nodiscard]] std::span<const Missing> vqlMissing();

} // namespace xanadu::fuzz

#endif // TESTS_FUZZ_LANGUAGES_FOUND_HPP
