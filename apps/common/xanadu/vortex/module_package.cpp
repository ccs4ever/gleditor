/**
 * @file module_package.cpp
 * @brief The module packager and the loader's seven checks
 *        (vortex-module-abi.md §6.8).
 */
#include "common/xanadu/vortex/module_package.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <set>
#include <string>
#include <utility>

#include "common/xanadu/resolver.hpp"
#include "common/xanadu/scroll.hpp"
#include "common/xanadu/segmented_ops_spool.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/store_tables.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"

namespace zigzag::vortex::abi {

namespace {

[[nodiscard]] Fault packageFault(const int check, const std::string &what) {
  return malformed(RefusalReason::MalformedPackage, "module package check " +
                                                        std::to_string(check) +
                                                        ": " + what);
}

[[nodiscard]] bool isHex64(const std::string_view text) {
  return text.size() == 64 && std::ranges::all_of(text, [](const char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

[[nodiscard]] std::optional<std::uint64_t>
parseUnsigned(const std::string_view text) {
  std::uint64_t out{};
  const auto *end     = text.data() + text.size();
  const auto [at, ec] = std::from_chars(text.data(), end, out);
  if (ec != std::errc{} || at != end || text.empty()) return std::nullopt;
  return out;
}

// `<start>:<length>:<scroll>`, the scroll the rest of the value because a
// scroll key itself contains colons.
[[nodiscard]] std::optional<ListedSpan> parseSpan(const std::string_view text) {
  const auto first = text.find(':');
  if (first == std::string_view::npos) return std::nullopt;
  const auto second = text.find(':', first + 1);
  if (second == std::string_view::npos) return std::nullopt;
  const auto start  = parseUnsigned(text.substr(0, first));
  const auto length = parseUnsigned(text.substr(first + 1, second - first - 1));
  const auto scroll = text.substr(second + 1);
  if (!start || !length || scroll.empty()) return std::nullopt;
  return ListedSpan{
      .scroll = std::string{scroll}, .start = *start, .length = *length};
}

[[nodiscard]] std::string spanText(const ListedSpan &span) {
  return std::to_string(span.start) + ":" + std::to_string(span.length) + ":" +
         span.scroll;
}

struct Interval {
  std::uint64_t start{};
  std::uint64_t end{};
  friend bool operator==(const Interval &, const Interval &) = default;
};

// Adjacent and overlapping intervals merged, as the container's span
// analysis merges them.
[[nodiscard]] std::vector<Interval> merged(std::vector<Interval> intervals) {
  std::ranges::sort(intervals, {}, &Interval::start);
  std::vector<Interval> out;
  for (const Interval &next : intervals) {
    if (next.end == next.start) continue;
    if (!out.empty() && next.start <= out.back().end)
      out.back().end = std::max(out.back().end, next.end);
    else
      out.push_back(next);
  }
  return out;
}

// A reader that answers what the store answers and records the first span
// it could not answer with verified bytes (check 7).
class VerifyingReader final : public xanadu::SpanReader {
public:
  explicit VerifyingReader(const xanadu::Store &store) : store_(store) {}
  [[nodiscard]] std::string
  read(const xanadu::PrimediaSpan &span) const override {
    auto resolved = store_.resolve(span);
    if (!resolved.isVerified() && !failed_) failed_ = span;
    return std::move(resolved.text);
  }
  [[nodiscard]] const std::optional<xanadu::PrimediaSpan> &failed() const {
    return failed_;
  }

private:
  const xanadu::Store &store_;
  mutable std::optional<xanadu::PrimediaSpan> failed_;
};

// The scroll a listed span names, as the module section spells it.
[[nodiscard]] std::optional<std::string>
listedScroll(const xanadu::Store &store, const xanadu::ScrollId id) {
  if (id == xanadu::localScroll) return std::string{"0"};
  const auto scroll = store.scroll(id);
  if (!scroll) return std::nullopt;
  return xanadu::scrollKey(*scroll);
}

} // namespace

Result<xanadu::SessionPackage> buildModulePackage(const xanadu::Store &store,
                                                  const PackageSigner &signer,
                                                  const RuntimeLimits &limits) {
  // Reading the side tables seals the store's pending metadata (its current
  // edition) as operations, so they are read first and every later read
  // sees the state the package carries; packaging the store again then
  // gives equal bytes.
  auto tables = xanadu::serializeStoreTables(store.storeTables());
  // The latest state, which head_version names: sealing filed its own
  // dimensions there, and the loader reads the same state.
  const auto version = store.latest();
  const auto fold    = store.rebuildManifold(version);
  const auto modules = storeModuleRank(fold, store);
  if (modules.size() != 1)
    return std::unexpected(fault(
        FaultKind::InvalidState,
        "a module package carries exactly one module; the store's rank has " +
            std::to_string(modules.size())));
  const CellRef module  = modules.front();
  const auto dimensions = storeDimensionList(fold);
  auto closure          = walkModuleClosure(fold, store,
                                            {.module     = module,
                                             .home       = fold.home(),
                                             .dimensions = dimensions,
                                             .maxCells = limits.closureCellsFor(
                                                 fold.textOf(module, store))});
  if (!closure) return std::unexpected(std::move(closure.error()));
  if (closure->recordedId && *closure->recordedId != closure->id)
    return std::unexpected(fault(FaultKind::IdentityMismatch,
                                 fold.textOf(module, store) + " hashes to " +
                                     closure->id.hex() + ", not its id row"));

  // Only the text the recompute reads: every cell of S_copy and every
  // dimension, which importCells reads by name (§6.8, §6.9).
  std::set<ListedSpan> listed;
  std::map<xanadu::ScrollId, std::vector<Interval>> intervals;
  const auto list = [&](const CellRef cell) -> Result<void> {
    for (const auto &span : fold.contentOf(cell)) {
      if (span.length == 0) continue;
      const auto scroll = listedScroll(store, span.scroll);
      if (!scroll)
        return std::unexpected(fault(
            FaultKind::Unsupported,
            "cell " + std::to_string(cell) + " reads scroll " +
                std::to_string(span.scroll) + ", which has no global name"));
      listed.insert(
          {.scroll = *scroll, .start = span.start, .length = span.length});
      intervals[span.scroll].push_back(
          {.start = span.start, .end = span.start + span.length});
    }
    return {};
  };
  for (const CellRef cell : closure->copySet)
    if (auto listedOk = list(cell); !listedOk)
      return std::unexpected(std::move(listedOk.error()));
  for (const CellRef dim : dimensions)
    if (auto listedOk = list(dim); !listedOk)
      return std::unexpected(std::move(listedOk.error()));

  xanadu::SessionPackage pkg;
  const auto &spool = store.segmentedOps();
  std::vector<xanadu::CompactOpNode> ops;
  if (spool.size() > 0)
    ops.assign(spool.rawOps() + 1, spool.rawOps() + 1 + spool.size());
  pkg.setManifestVersion(1)
      ->setMasterFingerprint(signer.masterFingerprint)
      ->setDeviceId(signer.deviceId)
      // Fixed: the digest excludes timestamps, and equal inputs give equal
      // bytes (§6.8).
      ->setTimestamp(0)
      ->setBaseVersion("0")
      ->setHeadVersion(store.latest().str())
      ->setOpsNodes(std::move(ops))
      ->setDeviceCert(signer.deviceCert)
      ->setStoreTables(std::move(tables))
      // importPackage requires the member; a module package bundles its
      // text as fragments only.
      ->setPrimediaSlice(std::span<const std::uint8_t>{});
  for (const auto &[scroll, spans] : intervals)
    for (const Interval &interval : merged(spans)) {
      const std::string text =
          store.read({.scroll = scroll,
                      .start  = interval.start,
                      .length = interval.end - interval.start});
      pkg.addScrollFragment(
          {.scrollId = scroll,
           .start    = interval.start,
           .length   = interval.end - interval.start,
           .bytes    = std::vector<std::uint8_t>(text.begin(), text.end()),
           .sha256   = {}});
    }
  pkg.setExtraField(std::string{xanadu::kModuleFormatKey},
                    std::to_string(kModuleManifestFormat))
      ->setExtraField(std::string{kModuleIdKey}, closure->id.hex())
      ->setExtraField(std::string{kModuleOpsFormatKey},
                      std::to_string(xanadu::opsSegmentFormatVersion))
      ->setExtraField(std::string{kModuleSpanCountKey},
                      std::to_string(listed.size()));
  std::size_t n = 0;
  for (const ListedSpan &span : listed)
    pkg.setExtraField(std::string{kModuleSpanKeyPrefix} + std::to_string(n++),
                      spanText(span));
  if (const auto signedOk = pkg.signWithDeviceKey(signer.devicePrivateKey);
      !signedOk)
    return std::unexpected(fault(
        FaultKind::Internal,
        std::string{"cannot sign the module package: "} +
            std::string{xanadu::validationErrorToString(signedOk.error())}));
  return pkg;
}

Result<std::vector<std::uint8_t>> packModule(const xanadu::Store &store,
                                             const PackageSigner &signer,
                                             const RuntimeLimits &limits) {
  auto pkg = buildModulePackage(store, signer, limits);
  if (!pkg) return std::unexpected(std::move(pkg.error()));
  auto bytes = xanadu::exportPackage(*pkg);
  if (!bytes)
    return std::unexpected(
        fault(FaultKind::Internal,
              std::string{"cannot serialize the module package: "} +
                  std::string{xanadu::validationErrorToString(bytes.error())}));
  return std::move(*bytes);
}

Result<LoadedPackage>
loadModulePackage(const std::span<const std::uint8_t> bytes,
                  const std::filesystem::path &directory,
                  const PackageTrust &trust, const RuntimeLimits &limits) {
  // Check 1: the container's own verification, signature always on.
  const std::optional<std::string_view> fingerprint =
      trust.expectedMasterFingerprint
          ? std::optional<std::string_view>{*trust.expectedMasterFingerprint}
          : std::nullopt;
  std::optional<std::span<const std::uint8_t, 32>> masterKey;
  if (trust.masterPublicKey) masterKey.emplace(*trust.masterPublicKey);
  auto imported = xanadu::importPackage(bytes, fingerprint, true, masterKey,
                                        trust.passphrase);
  if (!imported)
    return std::unexpected(packageFault(
        1, std::string{xanadu::validationErrorToString(imported.error())}));
  const xanadu::SessionPackage &pkg = *imported;
  if (pkg.rawManifest.size() > limits.moduleMaxManifestBytes)
    return std::unexpected(packageFault(
        2, "MANIFEST.tsv holds " + std::to_string(pkg.rawManifest.size()) +
               " bytes, over vortex.module.max_manifest_bytes"));
  auto manifest = xanadu::SessionManifest::parse(pkg.rawManifest);
  if (!manifest)
    return std::unexpected(packageFault(
        1, std::string{xanadu::validationErrorToString(manifest.error())}));

  // Check 2: the module section. Every module_* key is known, once.
  std::map<std::string, std::string, std::less<>> keys;
  for (const auto &[key, value] : manifest->extraFields) {
    if (!key.starts_with("module_")) continue;
    if (!keys.emplace(key, value).second)
      return std::unexpected(packageFault(2, "key " + key + " is duplicated"));
  }
  const auto key = [&](const std::string_view name) -> const std::string * {
    const auto found = keys.find(name);
    return found == keys.end() ? nullptr : &found->second;
  };
  const auto *format = key(xanadu::kModuleFormatKey);
  if (format == nullptr)
    return std::unexpected(
        packageFault(2, "no module_format key: not a module package"));
  if (*format != std::to_string(kModuleManifestFormat))
    return std::unexpected(
        packageFault(2, "module_format " + *format + " is not " +
                            std::to_string(kModuleManifestFormat)));
  const auto *idText = key(kModuleIdKey);
  if (idText == nullptr || !isHex64(*idText))
    return std::unexpected(
        packageFault(2, "module_id is missing or not 64 lowercase hex"));
  const auto listedId   = ModuleId::fromHex(*idText);
  const auto *opsFormat = key(kModuleOpsFormatKey);
  if (opsFormat == nullptr ||
      *opsFormat != std::to_string(xanadu::opsSegmentFormatVersion))
    return std::unexpected(packageFault(
        2, "module_ops_format " + (opsFormat ? *opsFormat : std::string{"-"}) +
               " is not the reader's " +
               std::to_string(xanadu::opsSegmentFormatVersion)));
  const auto *countText = key(kModuleSpanCountKey);
  const auto count      = countText ? parseUnsigned(*countText) : std::nullopt;
  if (!count)
    return std::unexpected(
        packageFault(2, "module_span_count is missing or not a number"));
  std::vector<ListedSpan> spans;
  std::size_t spanKeys = 0;
  for (const auto &[name, value] : keys) {
    if (name == kModuleSpanCountKey || !name.starts_with(kModuleSpanKeyPrefix))
      continue;
    ++spanKeys;
  }
  if (spanKeys != *count)
    return std::unexpected(packageFault(
        2, "module_span_count is " + *countText + " but the section lists " +
               std::to_string(spanKeys)));
  for (std::uint64_t n = 0; n < *count; ++n) {
    const std::string name =
        std::string{kModuleSpanKeyPrefix} + std::to_string(n);
    const auto *value = key(name);
    const auto span   = value ? parseSpan(*value) : std::nullopt;
    if (!span)
      return std::unexpected(packageFault(
          2, name + " is missing or not <start>:<length>:<scroll>"));
    spans.push_back(*span);
  }
  const std::set<std::string> known{
      std::string{xanadu::kModuleFormatKey}, std::string{kModuleIdKey},
      std::string{kModuleOpsFormatKey}, std::string{kModuleSpanCountKey}};
  for (const auto &[name, value] : keys)
    if (!known.contains(name) && !name.starts_with(kModuleSpanKeyPrefix))
      return std::unexpected(packageFault(2, "unknown key " + name));

  // Check 3: every member hash is recorded, so none was skipped (gap 1), and
  // every fragment has its manifest entry (gap 2).
  for (const auto &[field, value] :
       {std::pair{"primedia_sha256", &manifest->primediaSha256},
        std::pair{"ops_sha256", &manifest->opsSha256},
        std::pair{"device_cert_sha256", &manifest->deviceCertSha256},
        std::pair{"store_tables_sha256", &manifest->storeTablesSha256}})
    if (!isHex64(*value))
      return std::unexpected(
          packageFault(3, std::string{"the manifest records no "} + field));
  if (manifest->scrollFragmentEntries.size() != pkg.scrollFragments.size())
    return std::unexpected(packageFault(
        3, std::to_string(pkg.scrollFragments.size()) +
               " fragment members but " +
               std::to_string(manifest->scrollFragmentEntries.size()) +
               " scroll_fragment_ entries"));
  for (const auto &entry : manifest->scrollFragmentEntries) {
    const auto colon = entry.rfind(':');
    if (colon == std::string::npos || !isHex64(entry.substr(colon + 1)))
      return std::unexpected(
          packageFault(3, "fragment entry " + entry + " has no 64-hex hash"));
  }

  // Check 4: nothing but the module and its text.
  if (!manifest->linkPackageEntries.empty() || !pkg.linkPackages.empty())
    return std::unexpected(packageFault(4, "the package lists a link package"));
  if (!pkg.primediaSlice.empty())
    return std::unexpected(packageFault(4, "primedia.slice is not empty"));

  // Check 5: per scroll, the listed spans and the fragments cover the same
  // intervals.
  xanadu::StoreTables tables;
  try {
    tables = xanadu::deserializeStoreTables(pkg.storeTables);
  } catch (const std::exception &) {
    return std::unexpected(packageFault(5, "store.tables does not parse"));
  }
  const auto scrollIdOf =
      [&](const std::string &listed) -> std::optional<xanadu::ScrollId> {
    if (listed == "0") return xanadu::localScroll;
    for (std::size_t i = 0; i < tables.deployedScrolls.size(); ++i)
      if (xanadu::scrollKey(tables.deployedScrolls[i]) == listed)
        return static_cast<xanadu::ScrollId>(i + 1);
    return std::nullopt;
  };
  std::map<xanadu::ScrollId, std::vector<Interval>> wanted;
  for (const ListedSpan &span : spans) {
    const auto id = scrollIdOf(span.scroll);
    if (!id)
      return std::unexpected(packageFault(
          5, "span " + spanText(span) + " names a scroll store.tables lacks"));
    wanted[*id].push_back(
        {.start = span.start, .end = span.start + span.length});
  }
  std::map<xanadu::ScrollId, std::vector<Interval>> carried;
  for (const auto &fragment : pkg.scrollFragments) {
    if (fragment.scrollId != xanadu::localScroll &&
        fragment.scrollId > tables.deployedScrolls.size())
      return std::unexpected(
          packageFault(5, "fragment " + fragment.filename() +
                              " names a scroll store.tables lacks"));
    carried[fragment.scrollId].push_back(
        {.start = fragment.start, .end = fragment.start + fragment.length});
  }
  for (auto &[scroll, intervals] : wanted)
    intervals = merged(std::move(intervals));
  for (auto &[scroll, intervals] : carried)
    intervals = merged(std::move(intervals));
  for (const auto &[scroll, intervals] : wanted) {
    const auto have = carried.find(scroll);
    for (const Interval &interval : intervals)
      if (have == carried.end() ||
          std::ranges::find(have->second, interval) == have->second.end())
        return std::unexpected(packageFault(
            5, "missing fragment: scroll " + std::to_string(scroll) + " [" +
                   std::to_string(interval.start) + ", " +
                   std::to_string(interval.end) +
                   ") is listed and not carried"));
  }
  for (const auto &[scroll, intervals] : carried) {
    const auto want = wanted.find(scroll);
    for (const Interval &interval : intervals)
      if (want == wanted.end() ||
          std::ranges::find(want->second, interval) == want->second.end())
        return std::unexpected(packageFault(
            5, "unlisted primedia: scroll " + std::to_string(scroll) + " [" +
                   std::to_string(interval.start) + ", " +
                   std::to_string(interval.end) +
                   ") is carried and not listed"));
  }

  // Check 6: materialize, and every fragment landed (gap 3).
  xanadu::ImportStorePackageOptions options;
  options.adoptIncludedLinkPackages = false;
  options.acceptModulePackage       = true;
  auto materialized = xanadu::importStorePackage(pkg, directory, options);
  if (!materialized) {
    const std::string why{
        xanadu::validationErrorToString(materialized.error())};
    if (materialized.error() == xanadu::SessionValidationError::IoError)
      return std::unexpected(
          fault(FaultKind::Internal, "cannot write the package's store in " +
                                         directory.string() + ": " + why));
    return std::unexpected(packageFault(6, why));
  }
  if (materialized->materializedFragments < pkg.scrollFragments.size())
    return std::unexpected(
        packageFault(6, std::to_string(pkg.scrollFragments.size() -
                                       materialized->materializedFragments) +
                            " fragments did not materialize"));

  // Check 7: the recompute reads only verified bytes, and its id is the
  // section's.
  LoadedPackage out;
  out.store         = std::move(materialized->store);
  const auto &store = *out.store;
  // The state head_version names: the module store's latest.
  out.manifold   = store.rebuildManifold(store.latest());
  out.dimensions = storeDimensionList(out.manifold);
  if (out.dimensions.empty())
    return std::unexpected(packageFault(7, "the store has no d.dims rank"));
  auto verifying     = std::make_unique<VerifyingReader>(store);
  const auto &reader = *verifying;
  out.reader         = std::move(verifying);
  const auto modules = storeModuleRank(out.manifold, reader);
  if (modules.size() != 1)
    return std::unexpected(packageFault(7, "the store's d.stdlib rank holds " +
                                               std::to_string(modules.size()) +
                                               " modules, not one"));
  out.module   = modules.front();
  auto closure = walkModuleClosure(out.manifold, reader,
                                   {.module     = out.module,
                                    .home       = out.manifold.home(),
                                    .dimensions = out.dimensions,
                                    .maxCells   = limits.closureCellsFor(
                                        out.manifold.textOf(out.module,
                                                            reader))});
  if (const auto &failed = reader.failed())
    return std::unexpected(packageFault(
        7, "the recompute read scroll " + std::to_string(failed->scroll) +
               " [" + std::to_string(failed->start) + ", " +
               std::to_string(failed->start + failed->length) +
               ") and was not answered with verified bytes"));
  if (!closure) return std::unexpected(std::move(closure.error()));
  if (closure->id != listedId)
    return std::unexpected(packageFault(7, "the cells hash to " +
                                               closure->id.hex() +
                                               ", not module_id " + *idText));
  out.closure = std::move(*closure);
  out.origin  = storeModuleOrigin(out.manifold, reader, out.module);
  out.spans   = std::move(spans);
  std::ranges::sort(out.spans);
  return out;
}

} // namespace zigzag::vortex::abi
