/**
 * @file found.cpp
 * @brief The faults that the language fuzzers and their readers found, and
 *        what each design has that its language does not.
 */
#include "found.hpp"

#include <array>

namespace xanadu::fuzz {

std::span<const FoundFault> viconFound() { return {}; }
std::span<const Missing> viconMissing() { return {}; }
std::span<const FoundFault> vprologFound() { return {}; }
std::span<const Missing> vprologMissing() { return {}; }
std::span<const FoundFault> vlaceFound() { return {}; }
std::span<const Missing> vlaceMissing() { return {}; }
std::span<const FoundFault> vplFound() { return {}; }
std::span<const Missing> vplMissing() { return {}; }
std::span<const FoundFault> vqlFound() { return {}; }
std::span<const Missing> vqlMissing() { return {}; }

} // namespace xanadu::fuzz
