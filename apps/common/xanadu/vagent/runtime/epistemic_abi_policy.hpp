/**
 * @file epistemic_abi_policy.hpp
 * @brief Names the extended predicate policy master fields (P19 I4-1a,
 *        `i4-d2-design.md` 3.1) shared between the compiler, translator,
 *        and translator registry.
 */
#ifndef COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_POLICY_HPP
#define COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_POLICY_HPP

#include <string_view>

namespace xanadu::vagent::runtime {

inline constexpr std::string_view kEpistemicPolicyRecordName =
    "EpistemicPolicy";
inline constexpr std::string_view kPolicyEncodingField = "encoding";
inline constexpr std::string_view kPolicySignature     = "signature";
inline constexpr std::string_view kPolicyHash          = "hash";
inline constexpr std::string_view kPolicyDomain        = "domain";
inline constexpr std::string_view kPolicyGroupEpoch    = "group_epoch";
inline constexpr std::string_view kPolicyGroups        = "groups";

} // namespace xanadu::vagent::runtime

#endif // COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_POLICY_HPP
