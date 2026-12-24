/**
 * @file module_extensions.hpp
 * @brief The extension registry and the checks a runtime makes of what a
 *        module says it needs: its ABI range, its required extensions, and the
 *        extension or service each opcode row it holds names
 *        (vortex-module-abi-extensions.md §3, OAF-34, PR-25).
 *
 * The registry holds the extension ids a host's composition root has enabled
 * (Runtime::enableExtension). Nothing is enabled by default. The checks are
 * free functions over plain data, so each of the three sites in
 * module_runtime.cpp (finish, verifyAndLink, instantiate) makes one call and
 * the extension cards that follow add their own file and not a branch there.
 *
 * Producer-internal: names CellRef, so module_abi.hpp does not include it.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex::abi {

/// The extension ids a runtime implements. Thread-safe: contexts of one
/// runtime read it while a host may still be enabling the last installer.
class ExtensionRegistry {
public:
  /// std::invalid_argument for an empty id: no module record names one.
  void enable(std::string id);
  [[nodiscard]] bool has(std::string_view id) const;

private:
  mutable std::mutex mutex_;
  std::set<std::string, std::less<>> ids_;
};

/// Unsupported with an ExtensionDetail naming @p id: the one refusal for an
/// extension this runtime lacks, so a card that needs it elsewhere (the sandbox
/// at instantiate) refuses the same way.
[[nodiscard]] Fault unsupportedExtension(std::string id,
                                         const std::string &message);

/// Refuses a module whose ABI range this runtime cannot accept (§7.11): a
/// different major, or an `abi-min` above this runtime's minor. Unsupported
/// with an AbiDetail. @p have is a parameter so a test can name another
/// runtime.
[[nodiscard]] std::optional<Fault>
checkAbiRange(const AbiVersion &module, const std::string &path,
              const AbiVersion &have = kAbiVersion);

/// Refuses the first required extension of @p listed that @p registry has not
/// enabled, by name. An optional extension the runtime lacks is ignored
/// (§7.11).
[[nodiscard]] std::optional<Fault>
checkExtensions(std::span<const ExtensionRequirement> listed,
                const std::string &path, const ExtensionRegistry &registry);

/// An instruction of a module's op enumeration as the check reads it: its
/// cell and the Int64 it holds, absent when it holds none.
struct OpRow {
  CellRef op{noCell};
  std::optional<std::int64_t> ordinal;
  /// What a HostRequest asks for (hostServiceOf), empty for any other op.
  std::string service;
};

/// @p op of @p core as the checks read it.
[[nodiscard]] OpRow opRowOf(const VortexCore &core, CellRef op);

/// The row an ordinal names, or none. The real table is opcodeInfoAt; a test
/// supplies another to exercise rows the table does not have yet.
using RowLookup = std::function<const OpcodeInfo *(std::int64_t)>;
[[nodiscard]] const OpcodeInfo *tableRow(std::int64_t ordinal);

/// Checks every op of @p ops against the table (the two sites' shared rule):
/// an ordinal the table has no row for is Malformed{MalformedDescriptor}; so is
/// a row whose `extension` @p extensions does not list as required, and a row
/// whose `requiresService` @p services does not list as required, each naming
/// the op, the row, and the extension or service. A module may list an
/// extension or service it holds no row of.
[[nodiscard]] std::optional<Fault>
checkOpcodeRows(std::span<const OpRow> ops, const std::string &path,
                std::span<const ExtensionRequirement> extensions,
                std::span<const ServiceRequirement> services,
                const RowLookup &lookup = tableRow);

} // namespace zigzag::vortex::abi
