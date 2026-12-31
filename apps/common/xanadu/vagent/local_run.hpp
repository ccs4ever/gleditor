/**
 * @file local_run.hpp
 * @brief Runs one VAgent program's agent on a single-node MeshActorRuntime
 *        until it goes quiescent, and reads back what it saw and its
 *        variables: the `vagent run` command's work, shared with the mesh
 *        route that answers a VAgent job (OAF-23).
 */
#ifndef COMMON_XANADU_VAGENT_LOCAL_RUN_HPP
#define COMMON_XANADU_VAGENT_LOCAL_RUN_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/percept_codec.hpp"
#include "common/xanadu/vortex/actor_scheduler.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace xanadu::vagent {

struct LocalRunOptions {
  /// Every context's VM setup, the agent's own included: the limits, then
  /// the services a program may need (the VQL contract executor).
  zigzag::vortex::abi::VmSetup vmSetup;
  /// Applied to the scratch context the program lowers in.
  std::function<void(zigzag::vortex::WorkerContext &)> compileSetup;
  /// Applied to each incarnation's context before its genesis.
  std::function<void(zigzag::vortex::WorkerContext &)> contextSetup;
  /// The modules the program imports; without them it can import only the
  /// std: catalogs.
  ImportedModules imports;
  /// The adapter's `vagent.*` setting channel.
  std::function<std::optional<std::int64_t>(std::string_view)> setting;
  /// Fielded percepts staged on the root member after genesis.
  std::vector<PerceptSpec> sends;
  /// The grant every incarnation runs under.
  std::uint64_t maxInstructions{1'000'000};
  std::uint64_t maxCells{1'000'000};
  std::uint64_t maxOutputBytes{32'768};
  std::uint64_t maxSolutions{64};
  /// Turns pumped before the run is refused as not quiescent.
  std::size_t maxTurns{100'000};
  /// Consecutive mailbox services before one queued local wake is forced
  /// (ActorOptions::readyPerMessage).
  std::size_t readyPerMessage{zigzag::vortex::mesh::kDefaultReadyPerMessage};
  /// Told of each turn whose executor failed, and why; the actor is then down,
  /// but the run goes on with the rest. @p why is empty for a cause nothing
  /// names.
  std::function<void(std::string_view why)> turnFailed;
  /// Told, once for each thing it says, what went wrong in a turn that did not
  /// fail: a handler or a plan whose body failed, so that what it did is
  /// undone.
  std::function<void(std::string_view what)> bodyFailed;
  /// Given what the modules a turn called wrote, once the turn has finished; a
  /// turn that fails has written nothing. Without it they cannot write.
  std::function<void(std::string_view text)> output;
};

/// One of the root member's variables; nullopt when it is declared unset.
struct LocalVar {
  std::string key;
  std::optional<zigzag::vortex::CellValue> value;
};

struct LocalRun {
  std::size_t turns{0};
  /// The root member's `+d.seen` events, in order.
  std::vector<std::string> seen;
  /// The root member's own variables, in rank order; executor internals
  /// (`$` keys) are left out.
  std::vector<LocalVar> vars;
};

/// Why a run stopped. A diagnostic's detail is formatDiagnostic's text, which
/// a caller puts after a `path:` with no space; any other detail reads after
/// `path: `.
struct LocalRunError {
  std::string detail;
  bool diagnostic{false};
};

/// Compiles @p source, seeds a local lineage, spawns the program's agent,
/// wakes it once so Initialize runs, and pumps turns until neither a mailbox,
/// a parked deadline nor pending work is left.
[[nodiscard]] std::expected<LocalRun, std::vector<LocalRunError>>
runLocally(std::string_view source, const LocalRunOptions &options);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_LOCAL_RUN_HPP
