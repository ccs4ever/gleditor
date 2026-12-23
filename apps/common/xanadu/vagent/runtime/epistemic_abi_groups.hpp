/**
 * @file epistemic_abi_groups.hpp
 * @brief Names and cell budgets for `DependenceGroup` records, `$turn.groups`,
 *        and the diagnostic `$turn.group_resolve` surface (`I4-4`,
 *        `i4-d2-design.md` §3.1, §9.1) shared between the executor, emitted
 *        routines, and translator.
 */
#ifndef COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_GROUPS_HPP
#define COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_GROUPS_HPP

#include <cstdint>
#include <string_view>

namespace xanadu::vagent::runtime {

/// `DependenceGroup` record on `policy_master.groups` (`+d.grab`, `+d.step`,
/// sorted canonically by `group_id`).
inline constexpr std::string_view kGroupRecordName  = "DependenceGroup";
inline constexpr std::string_view kGroupId          = "group_id";
inline constexpr std::string_view kGroupDomain      = "domain";
inline constexpr std::string_view kGroupEpoch       = "epoch";
inline constexpr std::string_view kGroupRho         = "rho";
inline constexpr std::string_view kGroupAuditIssuer = "audit_issuer";
inline constexpr std::string_view kGroupAuditGrant  = "audit_grant";
inline constexpr std::string_view kGroupAuditSeq    = "audit_seq";
inline constexpr std::string_view kGroupAuditWall   = "audit_wall";
inline constexpr std::string_view kGroupMembers     = "members";

/// 1 root + 7 required fields * 2 + 2 (`members` list head) = 17 cells
/// (+2 when `audit_wall` is present, plus 1 cell per member occurrence).
inline constexpr std::int64_t kGroupBaseCells = 17;

/// `$turn.groups` input record for `groupEntry` (`I4-4`).
inline constexpr std::string_view kTurnGroups           = "groups";
inline constexpr std::string_view kGroupTurnPredicate   = "predicate";
inline constexpr std::string_view kGroupTurnDomain      = "domain";
inline constexpr std::string_view kGroupTurnGroups      = "groups";
inline constexpr std::string_view kGroupTurnGroupId     = "group_id";
inline constexpr std::string_view kGroupTurnRho         = "rho";
inline constexpr std::string_view kGroupTurnMembers     = "members";
inline constexpr std::string_view kGroupTurnAuditIssuer = "audit_issuer";
inline constexpr std::string_view kGroupTurnAuditGrant  = "audit_grant";
inline constexpr std::string_view kGroupTurnAuditSeq    = "audit_seq";
inline constexpr std::string_view kGroupTurnAuditWall   = "audit_wall";
inline constexpr std::string_view kGroupTurnExpectEpoch = "expect_epoch";
inline constexpr std::string_view kGroupTurnMaxSources  = "max_sources";
inline constexpr std::string_view kGroupTurnBoundIncarnations =
    "bound_incarnations";

/// `$turn.group_resolve`: TEST AND DIAGNOSTIC surface running
/// `rtResolveCandidateGroups_` in a rolled-back read-only turn (`I4-4` before
/// `I4-6` wires queries).
inline constexpr std::string_view kTurnGroupResolve      = "group_resolve";
inline constexpr std::string_view kGroupResolvePredicate = "predicate";
inline constexpr std::string_view kGroupResolveSources   = "sources";
inline constexpr std::string_view kGroupResolveCollapsed = "collapsed";
inline constexpr std::string_view kGroupResolveGroups    = "resolved_groups";

/// Refusal codes for dependence groups (`i4-d2-design.md` §9.1).
inline constexpr std::string_view kTurnResultInvalidDependencePartition =
    "InvalidDependencePartition";
inline constexpr std::string_view kTurnResultUnauthorizedDependenceAdmission =
    "UnauthorizedDependenceAdmission";
inline constexpr std::string_view kTurnResultDependentMeasurements =
    "DependentMeasurements";

} // namespace xanadu::vagent::runtime

#endif // COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_GROUPS_HPP
