/**
 * @file module_package_support.hpp
 * @brief Authors, signers and packages for the module package, cross-store
 *        and mesh admission suites (vortex-module-abi.md §6.8 to §6.10).
 */
#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/session_container.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/swarm.hpp"
#include "common/xanadu/vortex/module_package.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "module_test_support.hpp"

namespace module_test {

/// An author's device: a key and the one certificate it signs under.
struct Author {
  xanadu::MutableKeys keys{xanadu::createMutableKeys()};
  PackageSigner signer;

  explicit Author(const std::string &deviceId = "author_device") {
    signer.deviceId = deviceId;
    std::copy_n(keys.secretKey.bytes.begin(), 32,
                signer.devicePrivateKey.begin());
    signer.masterFingerprint = xanadu::computeSha256Hex(publicKey());
    signer.deviceCert        = certificate();
  }
  /// The device key the private key signs as.
  [[nodiscard]] std::array<std::uint8_t, 32> publicKey() const {
    xanadu::identity::StandardCryptoEngine engine;
    engine.setPrivateKeyRaw(signer.devicePrivateKey);
    return engine.publicKey().bytes;
  }
  /// A fresh certificate for the same key: it differs in its timestamp.
  [[nodiscard]] std::string certificate() const {
    auto cert = xanadu::createX509DelegationCertificate(
        publicKey(), signer.devicePrivateKey, signer.deviceId);
    EXPECT_TRUE(cert);
    return cert.value_or(std::string{});
  }
};

/// The module @p module of @p engine promoted into a store of its own.
template <class E>
xanadu::Store &authorStore(E &engine, const CellRef module,
                           xanadu::Store &store) {
  const auto exported = exportModule(engine.core, module, store, {});
  EXPECT_TRUE(exported) << exported.error().message;
  return store;
}

/// The package's manifest, edited by @p edit and signed again with the
/// author's key, so the container's own checks pass and a module check is
/// what refuses.
inline xanadu::SessionPackage
resigned(xanadu::SessionPackage pkg, const Author &author,
         const std::function<void(xanadu::SessionManifest &)> &edit) {
  auto manifest = xanadu::SessionManifest::parse(pkg.serializeManifest());
  EXPECT_TRUE(manifest);
  edit(*manifest);
  pkg.rawManifest = manifest->serialize();
  xanadu::identity::StandardCryptoEngine signer;
  signer.setPrivateKeyRaw(author.signer.devicePrivateKey);
  const auto signature = signer.sign(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t *>(pkg.rawManifest.data()),
      pkg.rawManifest.size()));
  EXPECT_TRUE(signature);
  std::ranges::copy(signature->bytes, pkg.signature.begin());
  return pkg;
}

inline std::vector<std::uint8_t> bytesOf(const xanadu::SessionPackage &pkg) {
  auto bytes = xanadu::exportPackage(pkg);
  EXPECT_TRUE(bytes) << (bytes
                             ? ""
                             : xanadu::validationErrorToString(bytes.error()));
  return bytes.value_or(std::vector<std::uint8_t>{});
}

/// The extra field @p key's value, replaced.
inline void setField(xanadu::SessionManifest &manifest, const std::string &key,
                     const std::string &value) {
  for (auto &[name, text] : manifest.extraFields)
    if (name == key) text = value;
}

} // namespace module_test
