#pragma once
/**
 * @file module_revocation.hpp
 * @brief Signed module revocations and the grow-only set a context links by
 *        (vortex-module-abi-extensions.md §9.5, OAF-23).
 *
 * A revocation names one module id, why it is withdrawn, and optionally the
 * module that replaces it. Its signer signs the canonical bencode of those
 * fields under the domain kModuleRevocationDomain, so a record cut from one
 * feed cannot be replayed as another kind of signed statement. A set only
 * grows: a record is added once its signature checks against a key the set
 * trusts, and nothing takes it back out. Readers hold an immutable snapshot,
 * so a linked call checks against one consistent set.
 *
 * The persisted form is an append-only file of bencoded records, one after
 * another. The design wants a cell store with d.revoke.* dimensions; the file
 * keeps the same grow-only shape until that store lands.
 */

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "common/xanadu/identity/identity_layout.hpp"
#include "common/xanadu/vortex/module_abi.hpp"

namespace xanadu::identity {
class StandardCryptoEngine;
}

namespace zigzag::vortex::abi {

/// The signing domain of a module revocation (§9.5).
inline constexpr std::string_view kModuleRevocationDomain =
    "xanadu-module-revocation-v1\n";

/// One signed statement that @p id is withdrawn.
struct ModuleRevocation {
  ModuleId id;
  ModuleRevocationReason reason{ModuleRevocationReason::Withdrawn};
  std::optional<ModuleId> supersededBy;
  /// The signer's own counter; two records for one id keep the higher.
  std::uint64_t sequence{};
  xanadu::identity::PubKey32 signer;
  xanadu::identity::Signature64 signature;
  friend bool operator==(const ModuleRevocation &,
                         const ModuleRevocation &) = default;
};

/// The reason's display name: "vulnerable", "superseded", "withdrawn" or
/// "malicious".
[[nodiscard]] std::string_view revocationReasonName(ModuleRevocationReason);

/// The bytes a signer signs after the domain: the canonical bencode of the
/// id, reason, sequence and supersededBy fields.
[[nodiscard]] std::string revocationSigningBytes(const ModuleRevocation &);

/// @p revocation with its signer and signature filled by @p engine.
[[nodiscard]] Result<ModuleRevocation>
signRevocation(const xanadu::identity::StandardCryptoEngine &engine,
               ModuleRevocation revocation);

/// The whole record as bencode, signature included: the persisted and
/// feed form.
[[nodiscard]] std::string encodeRevocation(const ModuleRevocation &);
/// A record from encodeRevocation's bytes; Malformed{MalformedPackage}
/// for anything else. The signature is not checked here.
[[nodiscard]] Result<ModuleRevocation> decodeRevocation(std::string_view);

/// The revocations a context links by: grow-only, signature-checked.
class RevocationList {
public:
  struct Snapshot {
    std::unordered_map<std::string, ModuleRevocation> byId; ///< by id hex
    std::uint64_t version{};
    [[nodiscard]] const ModuleRevocation *find(const ModuleId &id) const;
  };

  explicit RevocationList(std::vector<xanadu::identity::PubKey32> trusted);

  /// Adds @p revocation when its signer is trusted and its signature checks.
  /// A record already known, or older (by sequence) than the one held, is
  /// accepted without change. Refused for an untrusted signer or a
  /// signature that does not check; nothing in the set changes then.
  Result<void> add(const ModuleRevocation &revocation);

  /// The set as it stands; it never changes after it is returned.
  [[nodiscard]] std::shared_ptr<const Snapshot> snapshot() const;
  /// Bumped by every add that changed the set.
  [[nodiscard]] std::uint64_t version() const noexcept;

  /// Appends every record of the set to @p path that the file lacks, then
  /// syncs. The file only grows.
  Result<void> save(const std::filesystem::path &path) const;
  /// Adds every record of @p path, checking each signature. A record that
  /// fails is skipped and counted; a file that does not parse is Malformed.
  Result<std::size_t> load(const std::filesystem::path &path);

private:
  std::vector<xanadu::identity::PubKey32> trusted_;
  mutable std::mutex mutex_;
  std::shared_ptr<const Snapshot> snapshot_;
  std::atomic<std::uint64_t> version_{0};
};

} // namespace zigzag::vortex::abi
