/**
 * @file program.hpp
 * @brief A vagent source text as an `AgentProgram`: parsed and checked once,
 *        compiled into each agent's own arena on that agent's first turn
 *        (design §4.4, §11.1).
 *
 * The sealed program artifact of §11.1 does not exist yet, so `programRef` is
 * a hash of the source text and a format version: two hosts that hold the same
 * text agree on what a spawn names. When the artifact lands the ref becomes
 * the artifact's hash and `fromSource` becomes one way to make one.
 */
#ifndef COMMON_XANADU_VAGENT_RUNTIME_PROGRAM_HPP
#define COMMON_XANADU_VAGENT_RUNTIME_PROGRAM_HPP

#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vagent/runtime/agent_executor.hpp"
#include "common/xanadu/vagent/runtime/ast.hpp"
#include "common/xanadu/vagent/runtime/checker.hpp"
#include "common/xanadu/vagent/runtime/upgrade_schema.hpp"

namespace xanadu {
class Store;
class SystemStoreModel;
class SpanReader;
} // namespace xanadu
namespace zigzag {
class Manifold;
using CellRef = std::uint32_t;
} // namespace zigzag

namespace xanadu::vagent::runtime {

/// Bumped when the compiled shape of a program changes meaning, so a ref made
/// by an older compiler never names a program this one would build differently.
inline constexpr std::string_view kProgramFormat = "vagent-program-4";

struct NativeSettings {
  bool enabled{false};
  std::string start{"lazy"};
  std::string stagingDir{};
  std::size_t maxHosts{16};
  std::size_t maxGrants{8};
  std::string grantPolicy{"ask"};
  std::string terminalFilter{"strict"};
  std::vector<std::string> libraryPaths{};
  std::size_t memoryLimit{512 * 1024 * 1024};
  std::size_t maxFds{64};
  std::size_t ringBytes{1 * 1024 * 1024};
  std::size_t frameBytes{64 * 1024};
  std::size_t drainPerWake{256};
  std::size_t queueDepth{64};
  std::size_t poolThreads{4};
  std::size_t maxHandles{4096};
  std::size_t maxOutBytes{4096};
  std::chrono::milliseconds callGrace{2000};
  std::chrono::milliseconds restartBackoff{1000};
  std::chrono::milliseconds restartBackoffMax{60000};
  std::size_t maxFailedStarts{5};
  std::size_t logBytesPerSecond{16 * 1024};
  std::size_t opLogOps{1000000};
};

struct ClusterSettings {
  bool enabled{true};
  std::string trustPolicy{"pinned"};
  std::vector<std::string> trustedKeys{};
  std::string casDir{};
  std::uint64_t casMaxBytes{10737418240ULL};
  std::size_t inlineBundleBytes{1048576};
  std::size_t maxPackageBytes{67108864};
  std::size_t maxPendingFetches{32};
  std::size_t maxPendingFetchesPerPeer{4};
  std::chrono::milliseconds fetchTimeout{30000};
  std::size_t maxBundledLibs{32};
  std::size_t maxBundledLibBytes{33554432};
  bool allowHeterogeneousMigration{true};
  bool verifyTorrentPieces{true};
};

class CompiledProgram final : public AgentProgram {
public:
  CompiledProgram(CompiledProgram &&other) noexcept
      : unit_(std::move(other.unit_)), checked_(std::move(other.checked_)),
        ref_(std::move(other.ref_)), schema_(std::move(other.schema_)),
        programStore_(std::move(other.programStore_)),
        programManifold_(std::move(other.programManifold_)),
        agents_(std::move(other.agents_)),
        beliefEventDepth_(other.beliefEventDepth_),
        conditionFuel_(other.conditionFuel_),
        maintainBackoffMs_(other.maintainBackoffMs_) {
    checked_.unit = &unit_;
  }

  CompiledProgram &operator=(CompiledProgram &&other) noexcept {
    if (this != &other) {
      unit_              = std::move(other.unit_);
      checked_           = std::move(other.checked_);
      checked_.unit      = &unit_;
      ref_               = std::move(other.ref_);
      schema_            = std::move(other.schema_);
      programStore_      = std::move(other.programStore_);
      programManifold_   = std::move(other.programManifold_);
      agents_            = std::move(other.agents_);
      beliefEventDepth_  = other.beliefEventDepth_;
      conditionFuel_     = other.conditionFuel_;
      maintainBackoffMs_ = other.maintainBackoffMs_;
    }
    return *this;
  }

  /// Parse and check @p source. Every parse or check error comes back as one
  /// `name:line:col` line per error; warnings do not refuse.
  [[nodiscard]] static std::expected<CompiledProgram, std::string>
  fromSource(std::string_view source, std::string_view name = "<source>");

  /// Lower and compile a pre-parsed @p unit with an optional explicit @p ref.
  [[nodiscard]] static std::expected<CompiledProgram, std::string>
  fromUnit(Unit unit, std::string_view name = "<unit>",
           std::optional<std::string> ref = std::nullopt);

  [[nodiscard]] std::string_view programRef() const override { return ref_; }
  [[nodiscard]] std::expected<CompiledAgent, std::string>
  instantiate(zigzag::vortex::WorkerContext &context,
              std::string_view agentType) override;

  [[nodiscard]] const zigzag::Manifold *programManifold() const noexcept {
    return programManifold_.get();
  }
  [[nodiscard]] const xanadu::Store *programStore() const noexcept {
    return programStore_.get();
  }
  [[nodiscard]] const std::map<std::string, CompiledAgent> &
  agents() const noexcept {
    return agents_;
  }

  /// `vagent.runtime.belief_event_depth` for agents instantiated afterwards.
  CompiledProgram *setBeliefEventDepth(std::size_t rounds) noexcept {
    beliefEventDepth_ = rounds;
    return this;
  }
  /// `vagent.runtime.condition_fuel` for agents instantiated afterwards.
  CompiledProgram *setConditionFuel(std::size_t fuel) noexcept {
    conditionFuel_ = fuel;
    return this;
  }
  /// `vagent.maintain_backoff` (ms) for agents instantiated afterwards.
  CompiledProgram *setMaintainBackoffMs(std::int64_t backoffMs) noexcept {
    maintainBackoffMs_ = backoffMs;
    return this;
  }
  [[nodiscard]] std::size_t beliefEventDepth() const noexcept {
    return beliefEventDepth_;
  }
  [[nodiscard]] std::size_t conditionFuel() const noexcept {
    return conditionFuel_;
  }
  [[nodiscard]] std::int64_t maintainBackoffMs() const noexcept {
    return maintainBackoffMs_;
  }
  [[nodiscard]] const Unit &unit() const noexcept { return unit_; }
  [[nodiscard]] const CheckedUnit &checked() const noexcept { return checked_; }
  [[nodiscard]] bool declares(std::string_view agentType) const;
  [[nodiscard]] const UpgradeSchema &upgradeSchema() const { return *schema_; }

private:
  CompiledProgram(Unit unit, CheckedUnit checked, std::string ref,
                  std::shared_ptr<xanadu::Store> programStore       = nullptr,
                  std::shared_ptr<zigzag::Manifold> programManifold = nullptr,
                  std::map<std::string, CompiledAgent> agents       = {},
                  std::shared_ptr<const UpgradeSchema> schema       = nullptr)
      : unit_(std::move(unit)), checked_(std::move(checked)),
        ref_(std::move(ref)), schema_(std::move(schema)),
        programStore_(std::move(programStore)),
        programManifold_(std::move(programManifold)),
        agents_(std::move(agents)) {
    checked_.unit = &unit_;
  }

  Unit unit_;
  CheckedUnit checked_;
  std::string ref_;
  std::shared_ptr<const UpgradeSchema> schema_;
  std::shared_ptr<xanadu::Store> programStore_;
  std::shared_ptr<zigzag::Manifold> programManifold_;
  std::map<std::string, CompiledAgent> agents_;
  std::size_t beliefEventDepth_{
      static_cast<std::size_t>(vagentLimits()->runtime.beliefEventDepth)};
  std::size_t conditionFuel_{
      static_cast<std::size_t>(vagentLimits()->runtime.conditionFuel)};
  std::int64_t maintainBackoffMs_{kDefaultMaintainBackoffMs};
};

/// Everything a single-process host needs to run agents: a mesh runtime that
/// trusts only this node, an issuer, the adapter, and a sink that collects what
/// agents emit to the launcher's space. The `vagent run` command and the
/// end-to-end tests both build one.
///
/// The issuer is a local stand-in for the host's delegated device key: it
/// "signs" a ticket's parameters with a SHA-256 MAC under a random per-host
/// key. That authenticates nothing across hosts (the key never leaves the
/// process) but makes `parametersOf` refuse a capability this host did not
/// issue, which is the property the adapter relies on.
class LocalHost {
public:
  struct Options {
    AgentSettings settings{};
    NativeSettings nativeSettings{};
    ClusterSettings clusterSettings{};
    /// Per-turn instruction budget granted to every agent. Compiled routines
    /// are long straight-line opcode graphs, so the default is generous.
    std::uint64_t maxInstructions{vagentLimits()->runtime.maxInstructions};
    /// Optional test hooks.
    AgentClock clock{AgentClock::system()};
    /// Replace `clock` with one that starts at the system time and moves only
    /// when `advance` is called, so timers run deterministically.
    bool manualClock{false};
    /// The node's name is `author:device:epoch`, the shape `resume` demands of
    /// a checkpoint's origin, with the device named by its public key (the
    /// key that signs checkpoints). Unset `keys` mint a new device; passing a
    /// host's `deviceKeys()` with a larger epoch stands for that device
    /// restarted.
    std::string author{"local"};
    std::optional<xanadu::MutableKeys> keys;
    std::uint64_t epoch{1};

    [[nodiscard]] static Options fromStore(const xanadu::Store &store);
    [[nodiscard]] static Options
    fromManifold(const zigzag::Manifold &manifold,
                 std::optional<zigzag::CellRef> homeCell = std::nullopt,
                 const xanadu::SpanReader *reader        = nullptr);
    [[nodiscard]] static Options
    fromModel(const xanadu::SystemStoreModel &model);
  };

  explicit LocalHost(CompiledProgram program);
  LocalHost(CompiledProgram program, Options options);
  ~LocalHost();
  LocalHost(const LocalHost &)            = delete;
  LocalHost &operator=(const LocalHost &) = delete;

  [[nodiscard]] std::expected<identity::ActorPid,
                              zigzag::vortex::mesh::ActorError>
  launch(std::string_view agentType, std::string_view name,
         WireRecord args = {});
  [[nodiscard]] std::expected<identity::ActorPid,
                              zigzag::vortex::mesh::ActorError>
  launch(std::shared_ptr<CompiledProgram> program, std::string_view agentType,
         std::string_view name, WireRecord args = {});
  [[nodiscard]] std::expected<void, zigzag::vortex::mesh::ActorError>
  send(const identity::ActorPid &target, Envelope event);
  std::size_t pump(std::size_t maxTurns = 100000);
  /// Post an event of type @p type to @p target as a percept (§7.5), as a
  /// native skill's driver does; run `pump` to deliver it. Takes no mailbox
  /// slot and is heard before a checkpoint is accepted.
  void percept(const identity::ActorPid &target, std::string type,
               WireRecord fields = {});
  /// The native skills this host offers its agents (§5.3), keyed by qualified
  /// skill name. Bind before launching an agent that calls one.
  [[nodiscard]] HostBindings &bindings() noexcept { return bindings_; }

  /// Moves a manual clock forward, wakes agents whose timers fell due and
  /// pumps. Without `Options::manualClock` there is no clock to move, so it
  /// only ticks and pumps. Returns the turns run.
  std::size_t advance(std::chrono::milliseconds by,
                      std::size_t maxTurns = 100000);

  /// Events agents emitted `in outer`, in arrival order.
  [[nodiscard]] const std::vector<Envelope> &emissions() const noexcept {
    return emissions_;
  }
  [[nodiscard]] AgentExecutor &executor() noexcept { return *executor_; }
  [[nodiscard]] zigzag::vortex::mesh::MeshActorRuntime &runtime() noexcept {
    return *runtime_;
  }
  [[nodiscard]] CompiledProgram &program() noexcept { return *program_; }
  /// Retain a version without changing any actor or the default launch version.
  [[nodiscard]] std::shared_ptr<CompiledProgram>
  retainProgram(CompiledProgram program);
  /// Preserve pid and queued messages; failure leaves the old version active.
  [[nodiscard]] std::expected<void, TransferRefusal>
  upgrade(const identity::ActorPid &pid,
          std::shared_ptr<CompiledProgram> program,
          std::optional<std::uint64_t> instructionLimit = std::nullopt);
  /// The operator path for an actor under steady ingestion, which is rarely
  /// quiescent: pause admission (renewing the pause to cover @p timeout, so a
  /// long drain cannot lapse it), pump the reactor until the actor is quiet,
  /// upgrade with the pause required, and reopen admission whatever the
  /// outcome. Refuses `NotQuiescent` when the drain makes no progress or runs
  /// past @p timeout on the host's steady clock.
  [[nodiscard]] std::expected<void, TransferRefusal> upgradeQuiescing(
      const identity::ActorPid &pid, std::shared_ptr<CompiledProgram> program,
      std::chrono::milliseconds timeout,
      std::optional<std::uint64_t> instructionLimit = std::nullopt);
  /// The reconciler road: a non-epistemic agent carries its asks and staged
  /// effects across. The program is retained only after the pre-flight, and a
  /// reference already retained under another schema is refused by name.
  [[nodiscard]] std::expected<void, TransferRefusal>
  upgrade(const identity::ActorPid &pid, CompiledProgram program);
  /// The instruction and cell allowance a grant for @p programRef carries.
  /// The authorizer and the executor's resume probe both read it, so the
  /// pre-flight cannot drift from what the runtime would issue.
  [[nodiscard]] std::expected<ResumeLimits, zigzag::vortex::mesh::ActorError>
  grantLimits(std::string_view programRef) const;
  [[nodiscard]] const std::string &node() const noexcept { return node_; }
  [[nodiscard]] const xanadu::MutableKeys &deviceKeys() const noexcept {
    return keys_;
  }

  /// Let this host and @p peer deliver to each other, so an agent resumed on
  /// one can talk to its parent and children on the other. Both must outlive
  /// the connection.
  void connect(LocalHost &peer);

private:
  class Issuer;
  [[nodiscard]] std::expected<void, TransferRefusal> upgradeWith(
      const identity::ActorPid &pid, std::shared_ptr<CompiledProgram> program,
      std::optional<std::uint64_t> instructionLimit, bool requirePaused);
  std::shared_ptr<CompiledProgram> program_;
  std::map<std::string, std::shared_ptr<CompiledProgram>, std::less<>>
      programs_;
  AgentSettings settings_;
  AgentClock clock_;
  std::uint64_t maxInstructions_{};
  xanadu::MutableKeys keys_;
  std::string node_;
  std::filesystem::path seedRoot_;
  std::unique_ptr<Issuer> issuer_;
  /// Outlives the executor, whose in-flight effects it still holds.
  HostBindings bindings_;
  std::unique_ptr<zigzag::vortex::mesh::MeshActorRuntime> runtime_;
  std::unique_ptr<AgentExecutor> executor_;
  std::vector<Envelope> emissions_;
  std::shared_ptr<std::chrono::system_clock::time_point> manualNow_;
};

} // namespace xanadu::vagent::runtime

#endif // COMMON_XANADU_VAGENT_RUNTIME_PROGRAM_HPP
