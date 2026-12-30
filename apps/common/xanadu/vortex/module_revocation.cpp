/**
 * @file module_revocation.cpp
 * @brief Signed module revocations and the grow-only RevocationList.
 */
#include "common/xanadu/vortex/module_revocation.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "common/xanadu/bencode.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"

namespace zigzag::vortex::abi {
namespace {

namespace bencode = xanadu::bencode;

[[nodiscard]] std::span<const std::uint8_t> bytesOf(const std::string &text) {
  return {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()};
}

[[nodiscard]] bencode::Dict signedFields(const ModuleRevocation &r) {
  bencode::Dict fields;
  fields.emplace("id", bencode::Value::string(r.id.hex()));
  fields.emplace("reason",
                 bencode::Value::integer(static_cast<std::int64_t>(r.reason)));
  fields.emplace("sequence", bencode::Value::integer(
                                 static_cast<std::int64_t>(r.sequence)));
  if (r.supersededBy)
    fields.emplace("superseded-by",
                   bencode::Value::string(r.supersededBy->hex()));
  return fields;
}

[[nodiscard]] Fault packageFault(std::string message) {
  return malformed(RefusalReason::MalformedPackage,
                   "module revocation: " + std::move(message));
}

template <std::size_t N>
[[nodiscard]] std::optional<std::array<std::uint8_t, N>>
fixedBytes(const std::string &text) {
  if (text.size() != N) return std::nullopt;
  std::array<std::uint8_t, N> out{};
  std::ranges::transform(text, out.begin(), [](const char c) {
    return static_cast<std::uint8_t>(c);
  });
  return out;
}

[[nodiscard]] std::string keyHex(const xanadu::identity::PubKey32 &key) {
  static constexpr std::string_view kDigits = "0123456789abcdef";
  std::string out;
  for (const std::uint8_t b : key.bytes) {
    out.push_back(kDigits[b >> 4U]);
    out.push_back(kDigits[b & 0xFU]);
  }
  return out;
}

} // namespace

std::string_view revocationReasonName(const ModuleRevocationReason reason) {
  switch (reason) {
  case ModuleRevocationReason::Vulnerable:
    return "vulnerable";
  case ModuleRevocationReason::Superseded:
    return "superseded";
  case ModuleRevocationReason::Withdrawn:
    return "withdrawn";
  case ModuleRevocationReason::Malicious:
    return "malicious";
  }
  return "withdrawn";
}

std::string revocationSigningBytes(const ModuleRevocation &revocation) {
  return bencode::Value::dict(signedFields(revocation)).encode();
}

Result<ModuleRevocation>
signRevocation(const xanadu::identity::StandardCryptoEngine &engine,
               ModuleRevocation revocation) {
  const std::string message = revocationSigningBytes(revocation);
  const auto signature =
      engine.signWithDomain(kModuleRevocationDomain, bytesOf(message));
  if (!signature)
    return std::unexpected(
        fault(FaultKind::Refused, "the revocation of " + revocation.id.hex() +
                                      " could not be signed"));
  revocation.signer    = engine.publicKey();
  revocation.signature = *signature;
  return revocation;
}

std::string encodeRevocation(const ModuleRevocation &revocation) {
  auto fields = signedFields(revocation);
  fields.emplace("signer", bencode::Value::string(
                               std::string(revocation.signer.bytes.begin(),
                                           revocation.signer.bytes.end())));
  fields.emplace("signature", bencode::Value::string(std::string(
                                  revocation.signature.bytes.begin(),
                                  revocation.signature.bytes.end())));
  return bencode::Value::dict(std::move(fields)).encode();
}

Result<ModuleRevocation> decodeRevocation(const std::string_view bytes) {
  bencode::Value value;
  try {
    value = bencode::decode(bytes);
  } catch (const std::exception &error) {
    return std::unexpected(packageFault(error.what()));
  }
  if (!value.isDict()) return std::unexpected(packageFault("not a dictionary"));
  const auto text = [&](const std::string_view key) -> const std::string * {
    const auto found = value.find(key);
    if (!found || !found->isString()) return nullptr;
    return &found->asString();
  };
  const auto number =
      [&](const std::string_view key) -> std::optional<std::int64_t> {
    const auto found = value.find(key);
    if (!found || !found->isInteger()) return std::nullopt;
    return found->asInteger();
  };
  ModuleRevocation out;
  const auto *id = text("id");
  if (id == nullptr) return std::unexpected(packageFault("no id"));
  const auto parsed = ModuleId::fromHex(*id);
  if (!parsed)
    return std::unexpected(packageFault("the id is not 64 lowercase hex"));
  out.id            = *parsed;
  const auto reason = number("reason");
  if (!reason || *reason < 0 || *reason >= kModuleRevocationReasonCount)
    return std::unexpected(packageFault("the reason is out of range"));
  out.reason          = static_cast<ModuleRevocationReason>(*reason);
  const auto sequence = number("sequence");
  if (!sequence || *sequence < 0)
    return std::unexpected(packageFault("the sequence is missing"));
  out.sequence = static_cast<std::uint64_t>(*sequence);
  if (const auto *next = text("superseded-by")) {
    const auto superseded = ModuleId::fromHex(*next);
    if (!superseded)
      return std::unexpected(
          packageFault("superseded-by is not 64 lowercase hex"));
    out.supersededBy = *superseded;
  }
  const auto *signer    = text("signer");
  const auto *signature = text("signature");
  const auto key        = signer ? fixedBytes<32>(*signer) : std::nullopt;
  const auto sig        = signature ? fixedBytes<64>(*signature) : std::nullopt;
  if (!key || !sig)
    return std::unexpected(packageFault("the signer or signature is missing"));
  out.signer    = xanadu::identity::PubKey32{*key};
  out.signature = xanadu::identity::Signature64{*sig};
  // One record, one spelling: the bytes must be the canonical encoding.
  if (encodeRevocation(out) != bytes)
    return std::unexpected(packageFault("the record is not canonical"));
  return out;
}

const ModuleRevocation *
RevocationList::Snapshot::find(const ModuleId &id) const {
  const auto found = byId.find(id.hex());
  return found == byId.end() ? nullptr : &found->second;
}

RevocationList::RevocationList(std::vector<xanadu::identity::PubKey32> trusted)
    : trusted_(std::move(trusted)),
      snapshot_(std::make_shared<const Snapshot>()) {}

Result<void> RevocationList::add(const ModuleRevocation &revocation) {
  if (std::ranges::find(trusted_, revocation.signer) == trusted_.end())
    return std::unexpected(fault(
        FaultKind::Refused, "the revocation of " + revocation.id.hex() +
                                " is signed by " + keyHex(revocation.signer) +
                                ", which this context does not trust"));
  const xanadu::identity::StandardCryptoEngine verifier;
  const std::string message = revocationSigningBytes(revocation);
  if (!verifier.verifyWithDomain(revocation.signer, kModuleRevocationDomain,
                                 bytesOf(message), revocation.signature))
    return std::unexpected(
        fault(FaultKind::Refused, "the revocation of " + revocation.id.hex() +
                                      " has a signature that does not check"));
  const std::scoped_lock lock(mutex_);
  if (const auto *held = snapshot_->find(revocation.id);
      held != nullptr && held->sequence >= revocation.sequence)
    return {};
  auto next = std::make_shared<Snapshot>(*snapshot_);
  next->byId.insert_or_assign(revocation.id.hex(), revocation);
  next->version = snapshot_->version + 1;
  snapshot_     = std::move(next);
  version_.store(snapshot_->version, std::memory_order_release);
  return {};
}

std::shared_ptr<const RevocationList::Snapshot>
RevocationList::snapshot() const {
  const std::scoped_lock lock(mutex_);
  return snapshot_;
}

std::uint64_t RevocationList::version() const noexcept {
  return version_.load(std::memory_order_acquire);
}

namespace {

/// Every record of the file at @p path, in order; a missing file is empty.
[[nodiscard]] Result<std::vector<std::string>>
recordsOf(const std::filesystem::path &path) {
  std::vector<std::string> records;
  std::ifstream in(path, std::ios::binary);
  if (!in) return records;
  const std::string bytes((std::istreambuf_iterator<char>(in)),
                          std::istreambuf_iterator<char>());
  std::size_t pos = 0;
  while (pos < bytes.size()) {
    const std::size_t start = pos;
    try {
      std::ignore = bencode::decode(bytes, pos);
    } catch (const std::exception &error) {
      return std::unexpected(packageFault(path.string() + ": " + error.what()));
    }
    records.push_back(bytes.substr(start, pos - start));
  }
  return records;
}

/// Flushes @p file's bytes to stable storage (fsync, or _commit on Windows).
[[nodiscard]] bool syncFile(std::FILE *file) {
#ifdef _WIN32
  return ::_commit(::_fileno(file)) == 0;
#else
  return ::fsync(::fileno(file)) == 0;
#endif
}

} // namespace

Result<void> RevocationList::save(const std::filesystem::path &path) const {
  auto existing = recordsOf(path);
  if (!existing) return std::unexpected(existing.error());
  const auto current = snapshot();
  std::vector<std::string> keys;
  for (const auto &[hex, record] : current->byId) keys.push_back(hex);
  std::ranges::sort(keys);
  std::string tail;
  for (const auto &hex : keys) {
    const std::string record = encodeRevocation(current->byId.at(hex));
    if (std::ranges::find(*existing, record) == existing->end()) tail += record;
  }
  if (tail.empty()) return {};
#ifdef _WIN32
  std::FILE *file = ::_wfopen(path.c_str(), L"ab");
#else
  std::FILE *file = std::fopen(path.c_str(), "ab");
#endif
  if (file == nullptr)
    return std::unexpected(
        fault(FaultKind::Internal, "cannot append to " + path.string()));
  const bool wrote =
      std::fwrite(tail.data(), 1, tail.size(), file) == tail.size() &&
      std::fflush(file) == 0 && syncFile(file);
  std::fclose(file);
  if (!wrote)
    return std::unexpected(
        fault(FaultKind::Internal, "cannot write " + path.string()));
  return {};
}

Result<std::size_t> RevocationList::load(const std::filesystem::path &path) {
  auto records = recordsOf(path);
  if (!records) return std::unexpected(records.error());
  std::size_t skipped = 0;
  for (const auto &bytes : *records) {
    const auto record = decodeRevocation(bytes);
    if (!record || !add(*record)) ++skipped;
  }
  return skipped;
}

} // namespace zigzag::vortex::abi
