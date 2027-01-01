/**
 * @file module_sandbox.hpp
 * @brief ext.sandbox: the opcode profiles, the service check, and the
 *        per-instance quota (vortex-module-abi-extensions.md §4, OAF-35,
 *        PR-26).
 *
 * The profiles are one predicate over an opcode row, defined here and read by
 * every card that needs to say which rows a place admits (ext.targets names a
 * profile and adds none). The checks are free functions over plain data, so
 * module_runtime.cpp makes one call at instantiate and one at each arm, and
 * this file holds the logic.
 *
 * Producer-internal: names CellRef through OpRow, so module_abi.hpp does not
 * include it.
 */
#pragma once

#include <array>
#include <bitset>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_extensions.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"

namespace zigzag::vortex::abi {

/// The extension id a host enables to accept a SandboxProfile.
inline constexpr std::string_view kSandboxExtension = "ext.sandbox";

// -- the profiles (§4.3) -----------------------------------------------------

/// One line of tests/samples/vortex/sandbox_isolated.txt: whether the Isolated
/// profile admits the row, and why, as the file's reason code.
struct IsolatedDecision {
  bool allow{false};
  std::string_view reason;
};

/// The Isolated profile's decision for @p kind. A row this table does not name
/// is denied as `unclassified`, so an appended opcode row is refused until
/// someone decides it; the golden-file test fails until the file and this
/// function agree for every row of the opcode table.
[[nodiscard]] IsolatedDecision isolatedDecision(OpcodeKind kind) noexcept;

[[nodiscard]] std::string_view profileName(OpcodeProfile profile) noexcept;

/// Why a profile does not admit a row: the refusal reason and the clause that
/// completes "… is <row>, which <why>".
struct RowDenial {
  RefusalReason reason{RefusalReason::OpcodeForbidden};
  std::string why;
};

/// The one opcode-set predicate. A row is admitted by @p profile when:
///   Sealed    the mesh allowlist (meshRunnable), and the row names no
///             extension and no service;
///   Isolated  the golden file allows it;
///   Full      always;
/// and, for Isolated and Full, the row's `requiresService` is empty or in
/// @p services, and its `extension` is empty or enabled in @p extensions.
/// A service the profile does not list is ServiceForbidden; everything else
/// is OpcodeForbidden.
[[nodiscard]] std::optional<RowDenial>
rowDenial(const OpcodeInfo &row, OpcodeProfile profile,
          std::span<const std::string> services,
          const ExtensionRegistry &extensions);

/// Checks every op of a module's enumeration against @p profile, before
/// anything of the module is imported or run, and returns the services its
/// rows reach (sorted, once each). The first violation is
/// Refused{OpcodeForbidden} or Refused{ServiceForbidden}, naming the module,
/// the op's position in its enumeration, and the row. A cell that is no row of
/// the table is OpcodeForbidden: the profile cannot admit what it cannot
/// classify.
[[nodiscard]] Result<std::vector<std::string>>
checkOpcodeProfile(std::span<const OpRow> ops, const std::string &path,
                   const SandboxProfile &profile,
                   const ExtensionRegistry &extensions,
                   const RowLookup &lookup = tableRow);

// -- an instance's state (§4.2) ----------------------------------------------

/// What every body of a sandboxed instance's closure shares: the profile, the
/// services its rows reach, and the lifetime quota still unspent.
struct SandboxState {
  SandboxProfile profile;
  std::vector<std::string> used;
  BudgetLimit remainder;

  // -- ext.capabilities (extensions §5, OAF-36) ------------------------------
  // `profile.services` alone cannot carry a revocable grant: it is read at
  // every entry (`effectiveServices`/`checkServices`), but this file has no
  // access to a context's live grant table, so module_runtime.cpp recomputes
  // `profile.services` from the fields below at every entry
  // (`sandboxRefusal`), instead of baking the grant into it once at
  // instantiate. Without this, a revoked or expired grant would never be
  // re-checked and the service would stay reachable for the instance's life.
  /// True once a capability grant has narrowed this instance's services, so
  /// `profile.services` is live-recomputed instead of held fixed.
  bool capabilityGated{false};
  /// The sandbox's own declared services, present only when an explicit
  /// profile was given alongside grants (so the effective list is their
  /// intersection, §5.2); absent for a grants-only Full-profile instance,
  /// where the live granted set alone is the effective list.
  std::optional<std::vector<std::string>> baselineServices;
  /// Every Service-kind grant this instance received, by id, so liveness
  /// (revocation and expiry) can be re-read each entry; the name is cached
  /// to avoid a second grant-table lookup for the ones found live.
  std::vector<std::pair<std::uint64_t, std::string>> capabilityServiceGrants;
};

/// The services the instance may reach now. Today the profile's list; the
/// capability grants of ext.capabilities narrow it, re-read at every entry
/// by module_runtime.cpp's sandboxRefusal (see `capabilityGated` above).
[[nodiscard]] std::span<const std::string>
effectiveServices(const SandboxState &state) noexcept;

/// Refused{ServiceForbidden} when a service the instance's rows reach is not
/// in the effective list, checked at every arm.
[[nodiscard]] std::optional<Fault> checkServices(const SandboxState &state);

/// Budget, naming the dimension, when a dimension of the quota is at zero
/// ("instance quota"), so a call that cannot run says so before it starts.
[[nodiscard]] std::optional<Fault> spentQuota(const SandboxState &state);

/// The smaller of two allowances, dimension by dimension; an empty dimension
/// inherits the other.
[[nodiscard]] BudgetLimit narrower(const BudgetLimit &a, const BudgetLimit &b);

/// Subtracts what a call used. The activation depth is a cap, not a spend.
void spendQuota(BudgetLimit &remainder, const Usage &usage) noexcept;

/// The dimensions of one call whose allowance is the instance's remainder, so
/// the call's own stop can say it was the quota.
using QuotaBound = std::bitset<5>;
[[nodiscard]] QuotaBound quotaBound(const BudgetLimit &remainder,
                                    const BudgetLimit &allowed);

/// Marks a Budget fault whose dimension is in @p bound as the instance quota's.
void noteQuota(Fault &fault, const QuotaBound &bound);

} // namespace zigzag::vortex::abi
