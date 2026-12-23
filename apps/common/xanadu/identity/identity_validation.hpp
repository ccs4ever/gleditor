/**
 * @file identity_validation.hpp
 * @brief Merkle ledger validation pipeline and decentralized Oracle consensus.
 */
#ifndef XUDU_IDENTITY_VALIDATION_HPP
#define XUDU_IDENTITY_VALIDATION_HPP

#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "identity_layout.hpp"
#include "identity_limits.hpp"
#include "identity_serialization.hpp"

namespace xanadu::identity {

// 30 days in seconds (30 * 24 * 60 * 60)
inline constexpr std::uint64_t kMinVoterAgeSeconds = 30ULL * 86400ULL;

// Maximum allowed clock skew in seconds (5 minutes)
inline constexpr std::uint64_t kMaxClockSkewSeconds = 300ULL;

// MerkleProofElement and LedgerMerkleProof live in identity_layout.hpp: they
// are wire types now that a proof travels with the entry it covers, and
// identity_serialization.hpp cannot include this header to reach them.

/// Computes SHA-256 leaf hash of an IdentityEntry
[[nodiscard]] Hash32 computeLeafHash(const IdentityEntry &entry);

/// Computes SHA-256 leaf hash of a VoteEntry
[[nodiscard]] Hash32 computeLeafHash(const VoteEntry &vote);

/// Computes SHA-256 leaf hash from raw bencoded bytes
[[nodiscard]] Hash32
computeLeafHash(std::span<const std::uint8_t> bencodedData);

/**
 * @class EnginePipeline
 * @brief Transactional validation engine maintaining the Merkle tree and
 *        decentralized Oracle consensus state.
 */
class EnginePipeline {
public:
  EnginePipeline();
  ~EnginePipeline();

  EnginePipeline(const EnginePipeline & /*other*/);
  EnginePipeline &operator=(const EnginePipeline & /*other*/);
  EnginePipeline(EnginePipeline &&) noexcept;
  EnginePipeline &operator=(EnginePipeline &&) noexcept;

  // ==========================================================================
  // Transactional Staging & Commit
  // ==========================================================================

  /**
   * @brief Stages a new block of identities and votes for atomic validation.
   *
   * Verifies block index continuity, parent hash chaining, timestamp sanity,
   * voter 30-day age eligibility, and computes the candidate Merkle root.
   * If any invariant is violated, returns ValidationError and leaves staged
   * state empty.
   */
  [[nodiscard]] std::expected<void, ValidationError> stageBlock(
      const BlockHeader &header, std::span<const IdentityEntry> identities,
      std::span<const VoteEntry> votes, std::uint64_t currentSystemTime = 0);

  /// Atomically commits the staged block to the permanent ledger state.
  bool commitStage();

  /// Rolls back and drops all staged block data without polluting committed
  /// state.
  void rollbackStage();

  /// Whether a staged block is currently pending commit.
  [[nodiscard]] bool hasStagedBlock() const noexcept;

  // ==========================================================================
  // Direct Ledger Append (Local Authority / Genesis)
  // ==========================================================================

  [[nodiscard]] std::pair<std::uint64_t, Hash32>
  appendIdentity(IdentityEntry entry);

  [[nodiscard]] std::pair<std::uint64_t, Hash32> appendVote(VoteEntry vote);

  // ==========================================================================
  // Cryptographic Invariants & Queries
  // ==========================================================================

  /// Current committed 32-byte Merkle root.
  [[nodiscard]] Hash32 root() const;

  /// Lowercase 64-character hex representation of the Merkle root.
  [[nodiscard]] std::string rootHex() const;

  /// Total number of leaves in the Merkle tree.
  [[nodiscard]] std::size_t size() const;

  /// Whether the ledger is empty.
  [[nodiscard]] bool empty() const;

  /// Total number of committed blocks.
  [[nodiscard]] std::size_t blockCount() const;

  /// Retrieve committed block header by index.
  [[nodiscard]] std::optional<BlockHeader> blockHeader(std::size_t index) const;

  /// Generate a Merkle inclusion proof for a leaf at @p index.
  [[nodiscard]] std::optional<LedgerMerkleProof>
  generateProof(std::size_t leafIndex) const;

  /// Cryptographically verify inclusion of an entry under expectedRoot.
  [[nodiscard]] static bool verifyInclusion(const IdentityEntry &entry,
                                            const LedgerMerkleProof &proof,
                                            const Hash32 &expectedRoot);

  /// Find active identity record by normalized fingerprint.
  [[nodiscard]] const IdentityEntry *
  findIdentityByFingerprint(const Fingerprint &fp) const;

  /// Find all identity records linked to a verified email address.
  [[nodiscard]] std::vector<const IdentityEntry *>
  findIdentitiesByEmail(std::string_view email) const;

  // ==========================================================================
  // Oracle Weighted Consensus & Attestations
  // ==========================================================================

  /**
   * @brief Calculates voting power for a voter at a given timestamp.
   *
   * Requires voter identity to have existed in the ledger for >= 30 days.
   * Voting power = floor(log2(age_in_days)) + 1.
   * Returns 0 if voter not found or age < 30 days.
   */
  [[nodiscard]] std::uint64_t
  calculateVotingPower(const Fingerprint &voter,
                       std::uint64_t voteTimestamp) const;

  /**
   * @brief Returns the active quorum of top N Oracle candidates by weighted
   * vote.
   */
  [[nodiscard]] std::vector<Fingerprint>
  getActiveOracleQuorum(std::size_t quorumSize         = 5,
                        std::uint64_t currentTimestamp = 0) const;

  /**
   * @brief Verifies if an Oracle candidate is authorized in the active quorum.
   */
  [[nodiscard]] bool isOracleAuthorized(const Fingerprint &oracle,
                                        std::uint64_t timestamp,
                                        std::size_t quorumSize = 5) const;

  /**
   * @brief Verifies an Oracle attestation token against the active quorum,
   * expiration, and cryptographic signature.
   */
  [[nodiscard]] std::expected<void, ValidationError>
  verifyOracleAttestation(const OracleAttestation &att,
                          std::uint64_t currentTimestamp,
                          std::size_t quorumSize = 5) const;

  /**
   * @brief Verifies an Oracle attestation token against a specific oracle
   * public key, active quorum, and expiration.
   */
  [[nodiscard]] std::expected<void, ValidationError> verifyOracleAttestation(
      const OracleAttestation &att, const PubKey32 &oracleKey,
      std::uint64_t currentTimestamp, std::size_t quorumSize = 5) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/**
 * @class HashcashEngine
 * @brief Native, hardware-accelerated Hashcash Proof-of-Work verifier,
 *        miner, and anti-replay tracker.
 */
class HashcashEngine {
public:
  HashcashEngine();
  ~HashcashEngine();

  HashcashEngine(const HashcashEngine & /*other*/);
  HashcashEngine &operator=(const HashcashEngine & /*other*/);
  HashcashEngine(HashcashEngine &&) noexcept;
  HashcashEngine &operator=(HashcashEngine &&) noexcept;

  /// Counts leading zero bits in a 32-byte digest in constant time.
  [[nodiscard]] static std::size_t
  countLeadingZeroBits(const Hash32 &digest) noexcept;

  /// Computes SHA-256 Hashcash digest over (resource || timestamp || nonce).
  [[nodiscard]] static Hash32 computeDigest(std::string_view resource,
                                            std::uint64_t timestamp,
                                            std::uint64_t nonce) noexcept;

  /**
   * @brief Verifies a Hashcash stamp with strict invariant checks.
   *
   * Invariant 1: difficultyBits >= minDifficulty
   * Invariant 2: |currentSystemTime - timestamp| <= kMaxClockSkewSeconds
   * Invariant 3: countLeadingZeroBits(digest) >= difficultyBits
   * Invariant 4: No nonce replay within active timestamp window
   *
   * @param currentSystemTime Unix seconds. Deliberately has no default. It
   *        used to default to zero, zero meant "skip invariant 2 and skip
   *        pruning", and the only caller in the program took the default --
   *        so both were documented, tested, and never once enforced against
   *        a peer. An invariant a caller disables by saying nothing is not an
   *        invariant, so the caller now has to name its clock.
   */
  [[nodiscard]] std::expected<void, ValidationError>
  verify(std::string_view resource, std::uint64_t timestamp,
         std::uint64_t nonce, std::uint8_t difficultyBits,
         std::uint8_t minDifficulty, std::uint64_t currentSystemTime);

  /**
   * @brief Mints a Hashcash stamp by finding a nonce satisfying
   * targetDifficultyBits.
   */
  [[nodiscard]] static std::optional<std::uint64_t>
  mint(std::string_view resource, std::uint64_t timestamp,
       std::uint8_t targetDifficultyBits,
       std::uint64_t maxIterations =
           identityLimits().hashcash.maxMintIterations);

  /// Clears expired spent nonces older than the active window.
  void pruneSpentCache(std::uint64_t currentSystemTime);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::identity

#endif // XUDU_IDENTITY_VALIDATION_HPP
