/**
 * @file limits.cpp
 * @brief The limit registry, its reader and seeder, and the read-only
 *        settings-store opener (design/projects/limits-as-settings.md §3).
 */
#include "common/xanadu/limits.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>
#include <thread>
#include <unordered_map>

#include <stdlib.h>
#include <unistd.h>

#include <gleditor/logging.hpp>

#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/vpl/vpl_engine.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"

namespace xanadu {

namespace {

/// The notes of a row: `Role: <role> (unit: <unit>)[; <cost>]`.
template <class Owner> std::string notesOf(const LimitRow<Owner> &row) {
  const auto role = row.cost.empty()
                        ? std::format("Role: {} (unit: {})", row.role, row.unit)
                        : std::format("Role: {} (unit: {}); {}", row.role,
                                      row.unit, row.cost);
  return std::format("{}; range: {} to {}", role, row.min, row.max);
}

/// Appends the rows of one subsystem's table, projected through the member of
/// `EngineLimits` that holds its struct. A card adds one call to
/// `buildRegistry`; nothing else in this file changes.
template <class Owner, std::size_t N>
void add(std::vector<LimitEntry> &into, Owner EngineLimits::*const group,
         const std::array<LimitRow<Owner>, N> &rows) {
  for (const auto &row : rows) {
    into.push_back(LimitEntry{
        .key      = row.key,
        .unit     = row.unit,
        .min      = row.min,
        .max      = row.max,
        .fallback = row.fallback,
        .notes    = notesOf(row),
        .get      = [group, get = row.get](
                   const EngineLimits &limits) { return get(limits.*group); },
        .set = [group, set = row.set](
                   EngineLimits &limits,
                   const std::int64_t value) { set(limits.*group, value); },
    });
  }
}

/// `add` for a group nested one level down: `limits.*outer.*group`.
template <class Outer, class Owner, std::size_t N>
void add(std::vector<LimitEntry> &into, Outer EngineLimits::*const outer,
         Owner Outer::*const group,
         const std::array<LimitRow<Owner>, N> &rows) {
  for (const auto &row : rows) {
    into.push_back(LimitEntry{
        .key      = row.key,
        .unit     = row.unit,
        .min      = row.min,
        .max      = row.max,
        .fallback = row.fallback,
        .notes    = notesOf(row),
        .get =
            [outer, group, get = row.get](const EngineLimits &limits) {
              return get(limits.*outer.*group);
            },
        .set =
            [outer, group, set = row.set](EngineLimits &limits,
                                          const std::int64_t value) {
              set(limits.*outer.*group, value);
            },
    });
  }
}

std::vector<LimitEntry> buildRegistry() {
  std::vector<LimitEntry> entries;
  add(entries, &EngineLimits::abi, zigzag::vortex::kRuntimeLimitRows);
  add(entries, &EngineLimits::frame, zigzag::vortex::kFrameLimitRows);
  add(entries, &EngineLimits::logic, zigzag::vortex::kLogicLimitRows);
  add(entries, &EngineLimits::shape, zigzag::vortex::kShapeLimitRows);
  add(entries, &EngineLimits::scheduler, kSchedulerLimitRows);
  using zigzag::vortex::mesh::MeshLimits;
  const auto mesh = &EngineLimits::mesh;
  add(entries, mesh, &MeshLimits::actor, zigzag::vortex::mesh::kActorLimitRows);
  add(entries, mesh, &MeshLimits::host, zigzag::vortex::mesh::kHostLimitRows);
  add(entries, mesh, &MeshLimits::job, zigzag::vortex::mesh::kJobLimitRows);
  add(entries, mesh, &MeshLimits::transport,
      zigzag::vortex::mesh::kTransportLimitRows);
  add(entries, mesh, &MeshLimits::syntax,
      zigzag::vortex::mesh::kSyntaxLimitRows);
  add(entries, mesh, &MeshLimits::value, zigzag::vortex::mesh::kValueLimitRows);
  add(entries, mesh, &MeshLimits::result,
      zigzag::vortex::mesh::kResultLimitRows);
  add(entries, mesh, &MeshLimits::checkpoint,
      zigzag::vortex::mesh::kCheckpointLimitRows);
  add(entries, mesh, &MeshLimits::lens, zigzag::vortex::mesh::kLensLimitRows);
  add(entries, mesh, &MeshLimits::cli, zigzag::vortex::mesh::kCliLimitRows);
  // L2 rows, grouped.
  add(entries, &EngineLimits::step, zigzag::vortex::kStepLimitRows);
  add(entries, &EngineLimits::closure, zigzag::vortex::kClosureLimitRows);
  add(entries, &EngineLimits::guard, zigzag::vortex::kGuardLimitRows);
  add(entries, &EngineLimits::choice, zigzag::vortex::kChoiceLimitRows);
  add(entries, &EngineLimits::bindings, zigzag::vortex::kBindingsLimitRows);
  add(entries, &EngineLimits::projection, zigzag::vortex::kProjectionLimitRows);
  add(entries, &EngineLimits::orParallel, zigzag::vortex::kOrParallelLimitRows);
  add(entries, &EngineLimits::stdlib, zigzag::vortex::kStdLibLimitRows);
  add(entries, &EngineLimits::vql, vql::kVqlRunLimitRows);
  add(entries, &EngineLimits::vpl, vpl::kVplRunLimitRows);
  add(entries, &EngineLimits::vlace, vlace::kVlaceLimitRows);
  // L3 rows, grouped.
  add(entries, &EngineLimits::vqlCompile, vql::kVqlCompileLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::executor,
      vagent::kExecutorLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::parse,
      vagent::kParseLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::check,
      vagent::kCheckLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::compile,
      vagent::kCompileLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::meta,
      vagent::kMetaLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::inlang,
      vagent::kInlangLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::image,
      vagent::kImageLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::runtime,
      vagent::kRuntimeLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::cluster,
      vagent::kClusterLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::epistemic,
      vagent::kEpistemicLimitRows);
  add(entries, &EngineLimits::vagent, &vagent::VagentLimits::adapter,
      vagent::kAdapterLimitRows);
  // L6 rows, grouped.
  using zigzag::ZigzagLimits;
  const auto arena = &EngineLimits::arena;
  add(entries, arena, &ZigzagLimits::dimensionLookup,
      zigzag::kDimensionLookupLimitRows);
  add(entries, arena, &ZigzagLimits::prefix, zigzag::kArenaPrefixLimitRows);
  add(entries, arena, &ZigzagLimits::runtimeObject,
      zigzag::kRuntimeObjectLimitRows);
  add(entries, arena, &ZigzagLimits::frontier, zigzag::kFrontierLimitRows);
  add(entries, arena, &ZigzagLimits::sqlite, zigzag::kSqliteLimitRows);
  const auto quotation = &EngineLimits::quotation;
  add(entries, quotation, &QuotationLimits::resolve, kResolveLimitRows);
  add(entries, quotation, &QuotationLimits::preview, kPreviewLimitRows);
  add(entries, quotation, &QuotationLimits::overlay, kOverlayLimitRows);
  // L8: the evidence adapters.
  const auto evidenceGroup = &EngineLimits::evidence;
  add(entries, evidenceGroup, &evidence::EvidenceLimits::capture,
      evidence::kCaptureLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::effect,
      evidence::kEffectLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::communication,
      evidence::kCommunicationLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::mime,
      evidence::kMimeLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::subscription,
      evidence::kSubscriptionLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::workflow,
      evidence::kWorkflowLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::fediverse,
      evidence::kFediverseLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::irc,
      evidence::kIrcLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::imap,
      evidence::kImapLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::smtp,
      evidence::kSmtpLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::mailDraft,
      evidence::kMailDraftLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::mailConnect,
      evidence::kMailConnectLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::query,
      evidence::kQueryCompositionLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::window,
      evidence::kWindowCompositionLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::sqlPatch,
      evidence::kSqlPatchLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::caseStore,
      evidence::kCaseLimitRows);
  add(entries, evidenceGroup, &evidence::EvidenceLimits::credential,
      evidence::kCredentialLimitRows);
  // L7.
  add(entries, &EngineLimits::store, &StoreLimits::sessionContainer,
      kSessionContainerLimitRows);
  add(entries, &EngineLimits::store, &StoreLimits::pieceCache,
      kPieceCacheLimitRows);
  add(entries, &EngineLimits::store, &StoreLimits::lmdbCache,
      kLmdbCacheLimitRows);
  add(entries, &EngineLimits::publication, &PublicationLimits::inbox,
      kInboxLimitRows);
  add(entries, &EngineLimits::publication, &PublicationLimits::outbox,
      kOutboxLimitRows);
  add(entries, &EngineLimits::publication, &PublicationLimits::discovery,
      kDiscoveryLimitRows);
  add(entries, &EngineLimits::publication, &PublicationLimits::subscription,
      kSubscriptionLimitRows);
  add(entries, &EngineLimits::publication, &PublicationLimits::linkExchange,
      kLinkExchangeLimitRows);
  add(entries, &EngineLimits::swarm, &SwarmLimits::session,
      kSwarmSessionLimitRows);
  add(entries, &EngineLimits::swarm, &SwarmLimits::peer, kSwarmPeerLimitRows);
  add(entries, &EngineLimits::swarm, &SwarmLimits::rendezvous,
      kSwarmRendezvousLimitRows);
  add(entries, &EngineLimits::swarm, &SwarmLimits::wait, kSwarmWaitLimitRows);
  add(entries, &EngineLimits::swarm, &SwarmLimits::bencode, kBencodeLimitRows);
  add(entries, &EngineLimits::peerIdentity, &identity::IdentityLimits::hashcash,
      identity::kHashcashLimitRows);
  add(entries, &EngineLimits::peerIdentity,
      &identity::IdentityLimits::actorQueue, identity::kActorQueueLimitRows);
  add(entries, &EngineLimits::interaction, &InteractionLimits::view,
      kViewLimitRows);
  add(entries, &EngineLimits::interaction, &InteractionLimits::link,
      kLinkLimitRows);
  add(entries, &EngineLimits::interaction, &InteractionLimits::collaborator,
      kCollaboratorLimitRows);
  add(entries, &EngineLimits::interaction, &InteractionLimits::reader,
      kReaderLimitRows);
  add(entries, &EngineLimits::interaction, &InteractionLimits::host,
      kHostLimitRows);
  add(entries, &EngineLimits::interaction, &InteractionLimits::agent,
      kAgentRunLimitRows);
  return entries;
}

const std::vector<LimitEntry> &registry() {
  static const std::vector<LimitEntry> entries = buildRegistry();
  return entries;
}

std::string rangeText(const LimitEntry &entry) {
  return std::format("{} to {}", entry.min, entry.max);
}

/// Why @p value is not a value of @p entry, or nothing when it is.
std::optional<std::string> refusalOf(const LimitEntry &entry,
                                     const std::int64_t value) {
  if (value < entry.min || value > entry.max) {
    return std::format("{} is outside {}", value, rangeText(entry));
  }
  return std::nullopt;
}

} // namespace

std::span<const LimitEntry> limitRegistry() { return registry(); }

std::optional<std::reference_wrapper<const LimitEntry>>
findLimit(const std::string_view key) {
  static const auto index = [] {
    std::unordered_map<std::string_view, std::size_t> byKey;
    const auto &entries = registry();
    for (std::size_t i = 0; i < entries.size(); ++i) {
      byKey.emplace(entries[i].key, i);
    }
    return byKey;
  }();
  const auto it = index.find(key);
  if (it == index.end()) return std::nullopt;
  return std::cref(registry()[it->second]);
}

EngineLimits::Loaded EngineLimits::load(const SystemStoreModel &model) {
  Loaded loaded;
  if (!model.isValid()) {
    return loaded;
  }
  for (const auto &entry : registry()) {
    const auto values = model.getValues(entry.key);
    if (values.empty()) continue;
    const auto *const integer = std::get_if<std::int64_t>(&values.front());
    if (integer == nullptr) {
      loaded.refused.push_back(
          {std::string{entry.key}, "it is not an integer"});
      continue;
    }
    if (const auto why = refusalOf(entry, *integer)) {
      loaded.refused.push_back({std::string{entry.key}, *why});
      continue;
    }
    entry.set(loaded.limits, *integer);
  }
  return loaded;
}

EngineLimits EngineLimits::fromStore(const Store &store) {
  return fromModel(SystemStoreModel::fromStore(store));
}

EngineLimits EngineLimits::fromModel(const SystemStoreModel &model) {
  auto loaded = load(model);
  for (const auto &refusal : loaded.refused) {
    const auto fallback =
        findLimit(refusal.key).transform([](const auto entry) {
          return entry.get().fallback;
        });
    GLEDITOR_LOG_WARN("xuzz.limits", "ignoring {}: {}; keeping the default {}",
                      refusal.key, refusal.reason, fallback.value_or(0));
  }
  return std::move(loaded.limits);
}

std::expected<void, EngineLimits::Refusal>
EngineLimits::set(const std::string_view key, const std::int64_t value) {
  const auto entry = findLimit(key);
  if (!entry) {
    return std::unexpected(Refusal{std::string{key}, "there is no such limit"});
  }
  if (const auto why = refusalOf(*entry, value)) {
    return std::unexpected(Refusal{std::string{key}, *why});
  }
  entry->get().set(*this, value);
  return {};
}

std::optional<std::int64_t>
EngineLimits::value(const std::string_view key) const {
  return findLimit(key).transform(
      [this](const auto entry) { return entry.get().get(*this); });
}

void EngineLimits::apply(zigzag::vortex::WorkerContext &context) const {
  apply(context.vm);
  apply(context.stdlib);
}

void EngineLimits::apply(zigzag::vortex::VortexVM &vm) const {
  vm.setFrameLimits(frame)
      ->setClosureLimits(closure)
      ->setGuardLimits(guard)
      ->setScopedChoiceLimits(choice)
      ->setBindingsLimits(bindings)
      ->setProjectionLimits(projection)
      ->setStepLimits(step);
}

void EngineLimits::apply(zigzag::vortex::VortexStdLib &stdlib) const {
  stdlib.setGoalIterationBound(abi.goalMaxIterations)
      ->setModuleClosureBound(abi.moduleMaxClosureCells)
      ->setLogicLimits(logic)
      ->setStdLibLimits(this->stdlib);
}

void EngineLimits::apply(vql::VQLEngine &engine) const {
  engine.setShapeLimits(shape);
}

void EngineLimits::applyMesh() const {
  auto limits                 = mesh;
  limits.syntax.artifactNodes = abi.meshMaxArtifactNodes;
  zigzag::vortex::mesh::setMeshLimits(std::move(limits));
}

void EngineLimits::applyLanguages() const {
  vql::vqlCompileSnapshot().set(vqlCompile);
  vlace::vlaceSnapshot().set(vlace);
  vagent::vagentSnapshot().set(vagent);
}

void EngineLimits::applyArena() const {
  auto limits           = arena;
  limits.promotionCells = stdlib.promoteMaxCells;
  zigzag::setZigzagLimits(std::move(limits));
}

void EngineLimits::applyQuotation() const { setQuotationLimits(quotation); }

void EngineLimits::applyEvidence() const {
  evidence::setEvidenceLimits(evidence);
}

void EngineLimits::applyStoreAndNetwork() const {
  setStoreLimits(store);
  setPublicationLimits(publication);
  setSwarmLimits(swarm);
  identity::setIdentityLimits(peerIdentity);
  setInteractionLimits(interaction);
}

void EngineLimits::apply(vql::QueryExecutionOptions &options) const {
  options.maxCycles = vql.maxCycles;
}

void EngineLimits::apply(vpl::VPLEngine &engine) const {
  engine.setCycleBudget(vpl.maxCycles);
}

void EngineLimits::apply(
    zigzag::vortex::OrParallelCoordinator &coordinator) const {
  coordinator.setLimits(orParallel);
}

std::vector<SettingSpec> seedLimitSpecs() {
  std::vector<SettingSpec> specs;
  specs.reserve(registry().size());
  for (const auto &entry : registry()) {
    specs.push_back(SettingSpec{
        .name    = std::string{entry.key},
        .notes   = entry.notes,
        .schemas = {{.expectedTypes = {"integer"},
                     .defaultValues = {entry.fallback},
                     .bounds        = {{.min = entry.min, .max = entry.max}}}},
    });
  }
  return specs;
}

namespace {

/// How often a read that raced a writer is repeated before it is reported.
constexpr int kSnapshotAttempts = 8;
/// Pause between repeats: longer than one `Store::save` of a settings store.
constexpr std::chrono::milliseconds kSnapshotBackoff{5};

/// A file's bytes and the identity (size, mtime) it had on either side of the
/// read, so a torn read is a mismatch and not a guess.
struct FileRead {
  std::string bytes;
  bool present{false};
  bool stable{true};
};

FileRead readStable(const std::filesystem::path &path) {
  std::error_code ec;
  const auto identity = [&] {
    return std::pair{std::filesystem::file_size(path, ec),
                     std::filesystem::last_write_time(path, ec)};
  };
  FileRead read;
  if (!std::filesystem::exists(path, ec)) return read;
  read.present      = true;
  const auto before = identity();
  std::ifstream in(path, std::ios::binary);
  read.bytes.assign(std::istreambuf_iterator<char>(in), {});
  read.stable = identity() == before;
  return read;
}

/// A directory of our own under the temp directory, removed when it goes.
struct PrivateDirectory {
  std::filesystem::path path;
  PrivateDirectory() {
    auto pattern =
        (std::filesystem::temp_directory_path() / "gleditor-settings-XXXXXX")
            .string();
    if (::mkdtemp(pattern.data()) != nullptr) path = pattern;
  }
  PrivateDirectory(const PrivateDirectory &)            = delete;
  PrivateDirectory &operator=(const PrivateDirectory &) = delete;
  ~PrivateDirectory() {
    std::error_code ignored;
    if (!path.empty()) std::filesystem::remove_all(path, ignored);
  }
};

bool writeCopy(const std::filesystem::path &path, const std::string &bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  return static_cast<bool>(out);
}

} // namespace

std::expected<std::unique_ptr<Store>, SettingsStoreRefusal>
readSettingsStore(const std::filesystem::path &directory,
                  std::shared_ptr<UserPermascroll> permascroll) {
  // `Store::load` is not safe to point at a store another process saves:
  // `save` truncates ops.nodes and rewrites it in place, and `load` opens it
  // read-write and writes a segment header into a file it finds empty, so a
  // reader that arrives mid-save could overwrite the writer's header. The
  // user's files are therefore only ever read, by this function, into a
  // private copy that `load` opens instead; a copy taken while a save was in
  // flight is detected (the file changed under the read, or the pair does not
  // load as a valid settings store) and taken again.
  std::string lastFault = "the store changed while it was being read";
  for (int attempt = 0; attempt < kSnapshotAttempts; ++attempt) {
    if (attempt > 0) std::this_thread::sleep_for(kSnapshotBackoff);
    const auto ops    = readStable(directory / "ops.nodes");
    const auto tables = readStable(directory / "store.tables");
    if (!ops.present && !tables.present) {
      return std::unexpected(SettingsStoreRefusal{SettingsStoreAbsent{}});
    }
    if (!ops.stable || !tables.stable) continue;
    PrivateDirectory copy;
    if (copy.path.empty() ||
        (ops.present && !writeCopy(copy.path / "ops.nodes", ops.bytes)) ||
        (tables.present &&
         !writeCopy(copy.path / "store.tables", tables.bytes))) {
      return std::unexpected(SettingsStoreRefusal{SettingsStoreUnreadable{
          "cannot make a private copy of the settings store"}});
    }
    auto store = std::make_unique<Store>(permascroll);
    store->setSystem(true);
    // Every refusal a store shape can produce (`OpsSegmentUnreadable`,
    // `StoreTablesUnreadable`, the file `load` cannot open) is a
    // runtime_error: a torn copy and an unreadable store look alike here, and
    // the attempts that follow tell them apart.
    try {
      store->load(copy.path.string());
    } catch (const std::runtime_error &e) {
      lastFault = e.what();
      continue;
    }
    if (store->currentVersions().empty() && !store->latest().isZero()) {
      store->repointCurrentVersion(store->latest());
    }
    if (!SystemStoreModel::fromStore(*store).isValid()) {
      lastFault = "the store is not a settings store";
      continue;
    }
    return store;
  }
  return std::unexpected(
      SettingsStoreRefusal{SettingsStoreUnreadable{std::move(lastFault)}});
}

std::expected<std::unique_ptr<Store>, SettingsStoreRefusal>
readSettingsStore() {
  const auto directory = systemDocDirectory(SystemDocKind::Settings);
  // Asked first, because opening the author's permascroll creates it on a
  // machine that has none.
  std::error_code ec;
  if (!std::filesystem::exists(directory / "ops.nodes", ec) &&
      !std::filesystem::exists(directory / "store.tables", ec)) {
    return std::unexpected(SettingsStoreRefusal{SettingsStoreAbsent{}});
  }
  return readSettingsStore(directory,
                           PermascrollRegistry::instance().defaultUser());
}

} // namespace xanadu
