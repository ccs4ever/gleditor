/**
 * @file module_package.hpp
 * @brief Module packages as `.xuzzpkg` session containers
 *        (vortex-module-abi.md §6.8).
 *
 * A module package is the container reused as it is: the module store's
 * `ops.nodes` and `store.tables`, one scroll fragment per merged interval of
 * the text the digest reads, and a module section of `module_*` keys in the
 * signed `MANIFEST.tsv`. The container verifies its members with one flat
 * SHA-256 each under one Ed25519 signature; the loader closes the four gaps
 * that leaves for a module with its own seven checks, and the recomputed
 * ModuleId, not any manifest key, decides the module's identity.
 */
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/xanadu/session_container.hpp"
#include "common/xanadu/store_loader.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace xanadu {
class Store;
}

namespace zigzag::vortex::abi {

/// The module manifest keys (§6.8). One table: the packager writes them and
/// the loader's check 2 reads them.
/// `module_format` is xanadu::kModuleFormatKey (store_loader.hpp), the key
/// a session import refuses (PR-23).
inline constexpr std::string_view kModuleIdKey         = "module_id";
inline constexpr std::string_view kModuleOpsFormatKey  = "module_ops_format";
inline constexpr std::string_view kModuleSpanCountKey  = "module_span_count";
inline constexpr std::string_view kModuleSpanKeyPrefix = "module_span_";

/// Who signs a package. The certificate is the author's existing one: a
/// fresh certificate stamps the current time, so reusing it keeps equal
/// cells, spans, key and certificate at equal package bytes (§6.8).
struct PackageSigner {
  std::string deviceId;
  std::array<std::uint8_t, 32> devicePrivateKey{};
  /// 64 hex characters: the author's master fingerprint.
  std::string masterFingerprint;
  /// Base64 DER X.509 delegation certificate for the device key.
  std::string deviceCert;
};

/// A listed span of the module section: `<start>:<length>:<scroll>`, the
/// scroll `0` for the author's unsealed local scroll.
struct ListedSpan {
  std::string scroll;
  std::uint64_t start{};
  std::uint64_t length{};
  friend auto operator<=>(const ListedSpan &, const ListedSpan &) = default;
};

/// The container for the one module on @p store's d.stdlib rank, signed, as
/// a SessionPackage a caller may serialize with xanadu::exportPackage. The
/// closure walk lists the spans: the text span of every cell of S_copy and
/// of every dimension on the store's d.dims rank. Refusals: a store with
/// other than one module, the walk's, and IdentityMismatch when the cells
/// hash to an id other than the module's id row.
[[nodiscard]] Result<xanadu::SessionPackage>
buildModulePackage(const xanadu::Store &store, const PackageSigner &signer,
                   const RuntimeLimits &limits = {});

/// buildModulePackage, serialized.
[[nodiscard]] Result<std::vector<std::uint8_t>>
packModule(const xanadu::Store &store, const PackageSigner &signer,
           const RuntimeLimits &limits = {});

/// What the host vouches for when it loads a package (check 1).
struct PackageTrust {
  std::optional<std::string> expectedMasterFingerprint;
  std::optional<std::array<std::uint8_t, 32>> masterPublicKey;
  std::string passphrase;
};

/// A package that passed the seven checks: its store, materialized in the
/// host's directory, and the module the recompute found there.
struct LoadedPackage {
  std::unique_ptr<xanadu::Store> store;
  /// The store's texts as the loader read them: through Store::resolve, so
  /// a span outside the fragments reads as nothing. Declared after the
  /// store, which it borrows.
  std::unique_ptr<const xanadu::SpanReader> reader;
  Manifold manifold;
  CellRef module{noCell};
  /// The store's dimension list (§6.9), d.dims cell first.
  std::vector<CellRef> dimensions;
  /// The recompute over the store's cells: id, S_copy, vouch list.
  ModuleClosure closure;
  std::optional<ModuleOrigin> origin;
  /// The module section's listed spans, sorted.
  std::vector<ListedSpan> spans;
};

/// The loader's seven checks (§6.8). Every refusal is
/// Malformed{MalformedPackage} naming the check and the span, key or member
/// that failed, except IoError writing @p directory, which is the host's
/// failure and is Internal. Checks 1 to 5 run over the decoded container and
/// write nothing; check 6 materializes the store in @p directory; check 7
/// recomputes the id through a reader that refuses anything but verified
/// bytes. `vortex.module.max_manifest_bytes` bounds the manifest before the
/// module section is decoded.
[[nodiscard]] Result<LoadedPackage>
loadModulePackage(std::span<const std::uint8_t> bytes,
                  const std::filesystem::path &directory,
                  const PackageTrust &trust, const RuntimeLimits &limits = {});

} // namespace zigzag::vortex::abi
