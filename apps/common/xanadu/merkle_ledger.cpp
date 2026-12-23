/**
 * @file merkle_ledger.cpp
 * @brief Implementation of the append-only Merkle ledger for Ed25519 identity.
 */
#include "merkle_ledger.hpp"

#include <libtorrent/hasher.hpp>
#include <merklecpp.h>

#include "common/tsv.hpp"
#include "provenance.hpp"
#include "torrent.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>

#include "merkle_domain.hpp"

namespace xanadu {

namespace {

constexpr char kLeafDomain     = kMerkleLeafDomain;
constexpr char kInteriorDomain = kMerkleInteriorDomain;

void sha256_lt(const merkle::HashT<32> &l, const merkle::HashT<32> &r,
               merkle::HashT<32> &out) {
  libtorrent::hasher256 h;
  h.update(&kInteriorDomain, 1);
  h.update(reinterpret_cast<const char *>(l.bytes), 32);
  h.update(reinterpret_cast<const char *>(r.bytes), 32);
  const libtorrent::sha256_hash digest = h.final();
  std::memcpy(out.bytes, digest.data(), 32);
}

using LedgerTree = merkle::TreeT<32, sha256_lt>;
using LedgerPath = merkle::PathT<32, sha256_lt>;

std::string normalizeFingerprint(std::string_view fp) {
  std::string out;
  out.reserve(fp.size());
  for (const char c : fp) {
    if (!std::isspace(static_cast<unsigned char>(c))) {
      out.push_back(
          static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
  }
  return out;
}

std::string hexOf(std::span<const std::uint8_t> bytes) {
  static constexpr char hexChars[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (const auto b : bytes) {
    out.push_back(hexChars[(b >> 4) & 0x0f]);
    out.push_back(hexChars[b & 0x0f]);
  }
  return out;
}

template <std::size_t N>
std::optional<std::array<std::uint8_t, N>> bytesOfHex(std::string_view hex) {
  if (hex.size() != 2 * N) {
    return std::nullopt;
  }
  std::array<std::uint8_t, N> out{};
  for (std::size_t i = 0; i < N; ++i) {
    uint8_t hi = 0;
    uint8_t lo = 0;
    if (!merkle::decode_hex_digit(hex[2 * i], hi) ||
        !merkle::decode_hex_digit(hex[2 * i + 1], lo)) {
      return std::nullopt;
    }
    out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
  }
  return out;
}

/// The TSV shape this reader and writer agree on. Version 2 added device
/// revocations; a version 1 file is refused by number rather than read as a
/// ledger that might be missing them.
constexpr std::string_view kLedgerTsvVersion = "2";

std::string normalizeEmail(std::string_view email) {
  std::string out;
  out.reserve(email.size());
  for (const char c : email) {
    if (!std::isspace(static_cast<unsigned char>(c))) {
      out.push_back(
          static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
  }
  return out;
}

} // namespace

std::array<std::uint8_t, 32> sha256Digest(std::string_view data) {
  libtorrent::hasher256 h;
  h.update(data.data(), static_cast<int>(data.size()));
  const libtorrent::sha256_hash digest = h.final();
  std::array<std::uint8_t, 32> out{};
  std::memcpy(out.data(), digest.data(), 32);
  return out;
}

std::string toHex32(const std::array<std::uint8_t, 32> &bytes) {
  static constexpr char hexChars[] = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (const auto b : bytes) {
    out.push_back(hexChars[(b >> 4) & 0x0f]);
    out.push_back(hexChars[b & 0x0f]);
  }
  return out;
}

std::optional<std::array<std::uint8_t, 32>> fromHex32(std::string_view hex) {
  if (hex.size() != 64) {
    return std::nullopt;
  }
  std::array<std::uint8_t, 32> out{};
  for (std::size_t i = 0; i < 32; ++i) {
    uint8_t hi = 0;
    uint8_t lo = 0;
    if (!merkle::decode_hex_digit(hex[2 * i], hi) ||
        !merkle::decode_hex_digit(hex[2 * i + 1], lo)) {
      return std::nullopt;
    }
    out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
  }
  return out;
}

std::string IdentityKeyLink::canonicalForm() const {
  std::string s;
  s.reserve(128 + publicKeyArmored.size() + signature.size());
  s += "seq:" + std::to_string(sequence) + "\n";
  s += "fp:" + normalizeFingerprint(fingerprint) + "\n";
  s += "email:" + normalizeEmail(email) + "\n";
  s += "name:" + identity + "\n";
  if (!keyId.empty()) {
    s += "key_id:" + keyId + "\n";
  }
  if (!algorithm.empty()) {
    s += "alg:" + algorithm + "\n";
  }
  s += "time:" + std::to_string(timestamp) + "\n";
  s += "revoked:" + std::string(revoked ? "1" : "0") + "\n";
  if (!publicKeyArmored.empty()) {
    s += "pubkey:\n" + publicKeyArmored + "\n";
  }
  if (!signature.empty()) {
    s += "sig:\n" + signature + "\n";
  }
  return s;
}

std::array<std::uint8_t, 32> IdentityKeyLink::leafHash() const {
  // Tagged, to keep this out of the domain sha256_lt hashes interior nodes
  // into. sha256Digest stays an untagged SHA-256 because its other callers
  // want a plain digest rather than a tree leaf.
  return sha256Digest(kLeafDomain + canonicalForm());
}

std::string IdentityKeyLink::leafHashHex() const { return toHex32(leafHash()); }

bool MerkleProof::verify(
    const std::array<std::uint8_t, 32> &expectedRoot) const {
  std::array<std::uint8_t, 32> current = leafHash;
  for (const auto &elem : path) {
    merkle::HashT<32> l;
    merkle::HashT<32> r;
    merkle::HashT<32> out;
    if (elem.isLeft) {
      std::memcpy(l.bytes, elem.hash.data(), 32);
      std::memcpy(r.bytes, current.data(), 32);
    } else {
      std::memcpy(l.bytes, current.data(), 32);
      std::memcpy(r.bytes, elem.hash.data(), 32);
    }
    sha256_lt(l, r, out);
    std::memcpy(current.data(), out.bytes, 32);
  }
  return current == expectedRoot;
}

std::string MerkleProof::toTsv() const {
  std::string out;
  common::tsv::write(out, "leaf_index", std::to_string(leafIndex));
  common::tsv::write(out, "max_index", std::to_string(maxIndex));
  common::tsv::write(out, "leaf_hash", toHex32(leafHash));
  common::tsv::write(out, "root_hash", toHex32(rootHash));
  for (const auto &element : path) {
    common::tsv::write(out, "path",
                       std::string(element.isLeft ? "L:" : "R:") +
                           toHex32(element.hash));
  }
  return out;
}

std::optional<MerkleProof> MerkleProof::fromTsv(const std::string_view tsv) {
  const auto entries = common::tsv::read(tsv);
  if (!entries) {
    return std::nullopt;
  }
  MerkleProof proof;
  for (const auto &e : *entries) {
    if (e.key == "leaf_index") {
      proof.leafIndex = static_cast<std::size_t>(std::stoull(e.value));
    } else if (e.key == "max_index") {
      proof.maxIndex = static_cast<std::size_t>(std::stoull(e.value));
    } else if (e.key == "leaf_hash") {
      if (const auto hash = fromHex32(e.value)) {
        proof.leafHash = *hash;
      }
    } else if (e.key == "root_hash") {
      if (const auto hash = fromHex32(e.value)) {
        proof.rootHash = *hash;
      }
    } else if (e.key == "path" && e.value.size() >= 66) {
      const bool isLeft = (e.value[0] == 'L');
      if (const auto hash = fromHex32(std::string_view(e.value).substr(2))) {
        proof.path.push_back(Element{.hash = *hash, .isLeft = isLeft});
      }
    }
  }
  return proof;
}

struct MerkleLedger::Impl {
  /// One leaf in append order: a key link or a device revocation, by its
  /// index in that list. Kept so a copy replays the tree leaf for leaf.
  struct Leaf {
    bool revocation{false};
    std::size_t index{};
  };
  LedgerTree tree;
  std::vector<Leaf> order;
  std::vector<IdentityKeyLink> entries;
  std::vector<identity::DeviceRevocationRecord> revocations;
  std::map<std::string, std::size_t> byFingerprint;
  std::map<std::string, std::vector<std::size_t>> byEmail;
};

MerkleLedger::MerkleLedger() : impl_(std::make_unique<Impl>()) {}
MerkleLedger::~MerkleLedger()                                   = default;
MerkleLedger::MerkleLedger(MerkleLedger &&) noexcept            = default;
MerkleLedger &MerkleLedger::operator=(MerkleLedger &&) noexcept = default;

MerkleLedger::MerkleLedger(const MerkleLedger &other)
    : impl_(std::make_unique<Impl>()) {
  for (const auto &leaf : other.impl_->order) {
    if (leaf.revocation) {
      appendDeviceRevocation(other.impl_->revocations[leaf.index]);
    } else {
      appendKey(other.impl_->entries[leaf.index]);
    }
  }
}

MerkleLedger &MerkleLedger::operator=(const MerkleLedger &other) {
  if (this != &other) {
    MerkleLedger copy(other);
    impl_ = std::move(copy.impl_);
  }
  return *this;
}

std::pair<std::uint64_t, std::array<std::uint8_t, 32>>
MerkleLedger::appendKey(IdentityKeyLink entry) {
  entry.fingerprint = normalizeFingerprint(entry.fingerprint);
  entry.email       = normalizeEmail(entry.email);
  entry.sequence    = impl_->order.size();

  const auto leafDigest = entry.leafHash();
  const merkle::HashT<32> leaf(leafDigest.data());
  impl_->tree.insert(leaf);

  const std::size_t idx = impl_->entries.size();
  impl_->order.push_back({.revocation = false, .index = idx});
  impl_->entries.push_back(entry);
  impl_->byFingerprint[entry.fingerprint] = idx;
  impl_->byEmail[entry.email].push_back(idx);

  return {entry.sequence, root()};
}

std::array<std::uint8_t, 32> MerkleLedger::revocationLeafHash(
    const identity::DeviceRevocationRecord &record) {
  // A distinct first line keeps a revocation's canonical form from ever
  // equalling a key link's, whose first line is "seq:".
  std::string form = "kind:device_revocation\n";
  form += record.signingBuffer();
  form += "sig:" + hexOf(record.masterSignature.bytes) + "\n";
  return sha256Digest(kLeafDomain + form);
}

std::pair<std::uint64_t, std::array<std::uint8_t, 32>>
MerkleLedger::appendDeviceRevocation(identity::DeviceRevocationRecord record) {
  const std::uint64_t sequence = impl_->order.size();
  const auto leafDigest        = revocationLeafHash(record);
  const merkle::HashT<32> leaf(leafDigest.data());
  impl_->tree.insert(leaf);
  impl_->order.push_back(
      {.revocation = true, .index = impl_->revocations.size()});
  impl_->revocations.push_back(std::move(record));
  return {sequence, root()};
}

const std::vector<identity::DeviceRevocationRecord> &
MerkleLedger::deviceRevocations() const {
  return impl_->revocations;
}

std::size_t MerkleLedger::leafCount() const { return impl_->order.size(); }

std::array<std::uint8_t, 32> MerkleLedger::root() const {
  std::array<std::uint8_t, 32> out{};
  if (impl_->order.empty()) {
    return out;
  }
  const auto &r = impl_->tree.root();
  std::memcpy(out.data(), r.bytes, 32);
  return out;
}

std::string MerkleLedger::rootHex() const { return toHex32(root()); }

std::size_t MerkleLedger::size() const { return impl_->entries.size(); }

bool MerkleLedger::empty() const { return impl_->entries.empty(); }

const IdentityKeyLink &MerkleLedger::entry(std::size_t index) const {
  if (index >= impl_->entries.size()) {
    throw std::out_of_range("MerkleLedger entry index out of range");
  }
  return impl_->entries[index];
}

const std::vector<IdentityKeyLink> &MerkleLedger::entries() const {
  return impl_->entries;
}

MerkleProof MerkleLedger::generateProof(std::size_t index) const {
  if (index >= impl_->order.size()) {
    throw std::out_of_range("MerkleLedger index out of range for proof");
  }

  const auto pathPtr = impl_->tree.path(index);
  if (!pathPtr) {
    throw std::runtime_error("Could not extract Merkle path from tree");
  }

  MerkleProof proof;
  proof.leafIndex = pathPtr->leaf_index();
  proof.maxIndex  = pathPtr->max_index();
  std::memcpy(proof.leafHash.data(), pathPtr->leaf().bytes, 32);
  proof.rootHash = root();

  for (const auto &elem : *pathPtr) {
    MerkleProof::Element el;
    std::memcpy(el.hash.data(), elem.hash.bytes, 32);
    el.isLeft = (elem.direction == LedgerPath::PATH_LEFT);
    proof.path.push_back(el);
  }

  return proof;
}

bool MerkleLedger::verifyInclusion(
    const IdentityKeyLink &entry, const MerkleProof &proof,
    const std::array<std::uint8_t, 32> &expectedRoot) {
  if (entry.leafHash() != proof.leafHash) {
    return false;
  }
  return proof.verify(expectedRoot);
}

const IdentityKeyLink *
MerkleLedger::findByFingerprint(std::string_view fingerprint) const {
  const std::string norm = normalizeFingerprint(fingerprint);
  const auto it          = impl_->byFingerprint.find(norm);
  if (it == impl_->byFingerprint.end()) {
    return nullptr;
  }
  return &impl_->entries[it->second];
}

std::vector<const IdentityKeyLink *>
MerkleLedger::findByEmail(std::string_view email) const {
  const std::string norm = normalizeEmail(email);
  std::vector<const IdentityKeyLink *> result;
  const auto it = impl_->byEmail.find(norm);
  if (it != impl_->byEmail.end()) {
    for (const auto idx : it->second) {
      result.push_back(&impl_->entries[idx]);
    }
  }
  return result;
}

std::string MerkleLedger::toTsv() const {
  std::string out;
  common::tsv::write(out, "version", kLedgerTsvVersion);
  common::tsv::write(out, "root", rootHex());
  common::tsv::write(out, "count", std::to_string(size()));

  for (const auto &leaf : impl_->order) {
    if (leaf.revocation) {
      const auto &r = impl_->revocations[leaf.index];
      common::tsv::write(out, "revocation",
                         std::to_string(&leaf - impl_->order.data()));
      common::tsv::write(out, "serial", std::to_string(r.serialNumber));
      common::tsv::write(out, "device_key", hexOf(r.devicePublicKey.bytes));
      common::tsv::write(out, "master_fp", r.masterFingerprint.toString());
      common::tsv::write(out, "date", std::to_string(r.revocationDate));
      common::tsv::write(out, "reason",
                         std::to_string(static_cast<unsigned>(r.reason)));
      common::tsv::write(out, "master_signature",
                         hexOf(r.masterSignature.bytes));
      continue;
    }
    const auto &e = impl_->entries[leaf.index];
    common::tsv::write(out, "entry", std::to_string(e.sequence));
    common::tsv::write(out, "fingerprint", e.fingerprint);
    common::tsv::write(out, "email", e.email);
    common::tsv::write(out, "identity", e.identity);
    common::tsv::write(out, "key_id", e.keyId);
    common::tsv::write(out, "timestamp", std::to_string(e.timestamp));
    common::tsv::write(out, "revoked", e.revoked ? "true" : "false");
    common::tsv::write(out, "public_key", e.publicKeyArmored);
    common::tsv::write(out, "signature", e.signature);
  }
  return out;
}

MerkleLedger MerkleLedger::fromTsv(const std::string_view tsv) {
  MerkleLedger ledger;
  const auto entries = common::tsv::read(tsv);
  if (!entries) {
    throw std::runtime_error("identity ledger TSV: malformed or truncated");
  }
  const auto version = std::ranges::find(*entries, std::string_view("version"),
                                         &common::tsv::Entry::key);
  if (version == entries->end() || version->value != kLedgerTsvVersion) {
    throw std::runtime_error(
        "identity ledger TSV version " +
        (version == entries->end() ? std::string("(none)") : version->value) +
        ", expected " + std::string(kLedgerTsvVersion));
  }
  IdentityKeyLink link;
  identity::DeviceRevocationRecord revocation;
  enum class Open : std::uint8_t { None, Link, Revocation };
  Open open         = Open::None;
  const auto append = [&] {
    if (Open::Link == open) {
      ledger.appendKey(std::move(link));
      link = IdentityKeyLink{};
    } else if (Open::Revocation == open) {
      ledger.appendDeviceRevocation(revocation);
      revocation = identity::DeviceRevocationRecord{};
    }
    open = Open::None;
  };
  // A field this reader cannot parse refuses the file: a revocation read as
  // zeros would be a revocation of nothing.
  const auto bad = [](std::string_view field) {
    throw std::runtime_error("identity ledger TSV: unreadable " +
                             std::string(field));
  };
  for (const auto &entry : *entries) {
    if ("entry" == entry.key) {
      append();
      open = Open::Link;
    } else if ("revocation" == entry.key) {
      append();
      open = Open::Revocation;
    } else if (Open::Revocation == open) {
      if ("serial" == entry.key) {
        revocation.serialNumber = std::stoull(entry.value);
      } else if ("device_key" == entry.key) {
        const auto key = bytesOfHex<32>(entry.value);
        if (!key) {
          bad(entry.key);
        } else {
          revocation.devicePublicKey.bytes = *key;
        }
      } else if ("master_fp" == entry.key) {
        const auto fp = identity::Fingerprint::fromString(entry.value);
        if (!fp) {
          bad(entry.key);
        } else {
          revocation.masterFingerprint = *fp;
        }
      } else if ("date" == entry.key) {
        revocation.revocationDate = std::stoull(entry.value);
      } else if ("reason" == entry.key) {
        revocation.reason =
            static_cast<identity::RevocationReason>(std::stoul(entry.value));
      } else if ("master_signature" == entry.key) {
        const auto sig = bytesOfHex<64>(entry.value);
        if (!sig) {
          bad(entry.key);
        } else {
          revocation.masterSignature.bytes = *sig;
        }
      }
    } else if (Open::Link != open) {
      continue;
    } else if ("fingerprint" == entry.key) {
      link.fingerprint = entry.value;
    } else if ("email" == entry.key) {
      link.email = entry.value;
    } else if ("identity" == entry.key) {
      link.identity = entry.value;
    } else if ("key_id" == entry.key) {
      link.keyId = entry.value;
    } else if ("timestamp" == entry.key) {
      link.timestamp = std::stoull(entry.value);
    } else if ("revoked" == entry.key) {
      link.revoked = "true" == entry.value;
    } else if ("public_key" == entry.key) {
      link.publicKeyArmored = entry.value;
    } else if ("signature" == entry.key) {
      link.signature = entry.value;
    }
  }
  append();
  if (const auto expectedRoot = std::ranges::find(
          *entries, std::string_view("root"), &common::tsv::Entry::key);
      expectedRoot != entries->end() &&
      expectedRoot->value != ledger.rootHex()) {
    throw std::runtime_error("identity ledger TSV: root mismatch (expected " +
                             expectedRoot->value + ", got " + ledger.rootHex() +
                             ")");
  }
  return ledger;
}

bool MerkleLedger::saveToFile(const std::string &path) const {
  static std::atomic<std::uint64_t> tmpSeq{0};
  const std::filesystem::path target(path);
  std::filesystem::path tmp = target;
  tmp +=
      ".tmp." + std::to_string(tmpSeq.fetch_add(1, std::memory_order_relaxed));

  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      return false;
    }
    const std::string tsv = toTsv();
    out.write(tsv.data(), static_cast<std::streamsize>(tsv.size()));
    out.flush();
    out.close();
    if (!out.good()) {
      std::error_code ec;
      std::filesystem::remove(tmp, ec);
      return false;
    }
  }

  std::error_code ec;
  std::filesystem::rename(tmp, target, ec);
  if (ec) {
    std::error_code removeEc;
    std::filesystem::remove(tmp, removeEc);
    return false;
  }
  return true;
}

std::optional<MerkleLedger>
MerkleLedger::loadFromFile(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in.is_open()) {
    return std::nullopt;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  return fromTsv(ss.str());
}

MadeTorrent MerkleLedger::sealToTorrent(std::string_view name,
                                        std::uint64_t pieceLength) const {
  std::vector<TorrentContent> files;
  const std::string ledgerTsv  = toTsv();
  const std::string rootHexStr = rootHex() + "\n";

  std::string keysConcat;
  for (const auto &e : impl_->entries) {
    if (!e.publicKeyArmored.empty()) {
      keysConcat += e.publicKeyArmored + "\n";
    }
  }

  files.push_back(TorrentContent{.path = "LEDGER.tsv", .data = ledgerTsv});
  files.push_back(TorrentContent{.path = "ROOT.hex", .data = rootHexStr});
  if (!keysConcat.empty()) {
    files.push_back(TorrentContent{.path = "KEYS.pub", .data = keysConcat});
  }

  return makeTorrent(files, std::string(name), pieceLength);
}

bool MerkleLedger::verifyProvenanceAuthor(
    const Author &author, const SignedProvenance &prov,
    const std::array<std::uint8_t, 32> &expectedRoot,
    std::string *errorMsg) const {
  if (!author.named()) {
    if (errorMsg) {
      *errorMsg = "Author record is missing name or email";
    }
    return false;
  }

  const auto links = findByEmail(author.email);
  if (links.empty()) {
    if (errorMsg) {
      *errorMsg = "No verified ledger entry found for email: " + author.email;
    }
    return false;
  }

  const IdentityKeyLink *matched = nullptr;
  const std::string wantedFp =
      !author.signingKey.empty() ? normalizeFingerprint(author.signingKey) : "";

  for (const auto *link : links) {
    if (link->revoked) {
      continue;
    }
    if (!wantedFp.empty()) {
      if (link->fingerprint == wantedFp ||
          link->fingerprint.ends_with(wantedFp) ||
          link->keyId == author.signingKey) {
        matched = link;
        break;
      }
    } else {
      matched = link;
      break;
    }
  }

  if (!matched) {
    if (errorMsg) {
      *errorMsg = "No active non-revoked key matches author key specification";
    }
    return false;
  }

  // Verify inclusion proof
  const MerkleProof proof = generateProof(matched->sequence);
  if (!verifyInclusion(*matched, proof, expectedRoot)) {
    if (errorMsg) {
      *errorMsg = "Merkle inclusion proof failed against expected ledger root";
    }
    return false;
  }

  // If GnuPG is available and a signature was provided, check the signature
  if (!prov.signature.empty() && gpgAvailable()) {
    const auto check = verifyProvenance(prov);
    if (!check.signatureValid) {
      if (errorMsg) {
        *errorMsg = "Signature verification failed: " + check.detail;
      }
      return false;
    }
    if (!check.fingerprint.empty()) {
      const std::string sigFp = normalizeFingerprint(check.fingerprint);
      if (sigFp != matched->fingerprint &&
          !matched->fingerprint.ends_with(sigFp)) {
        if (errorMsg) {
          *errorMsg = "Signer fingerprint mismatch: expected " +
                      matched->fingerprint + " but signature was from " + sigFp;
        }
        return false;
      }
    }
  }

  return true;
}

} // namespace xanadu
