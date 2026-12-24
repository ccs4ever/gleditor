/**
 * @file driver.hpp
 * @brief The vicon driver: owns the arena/core/VM, or borrows a host's,
 *        compiles, and resumes the top-level generator (spec §8.2).
 *
 * resume() answers in the §4.1 currency: an optional CellRef, where nullopt
 * is Icon failure — the sequence ran dry — not an error. Rendering to text
 * happens only at the arena boundary (the same boundary Version::materialize
 * draws).
 */
#ifndef COMMON_XANADU_VICON_DRIVER_HPP
#define COMMON_XANADU_VICON_DRIVER_HPP

#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "gleditor/cpp26.hpp"

namespace xanadu::vicon {

struct DriverError {
  CompileError code{CompileError::UnexpectedToken};
  std::string detail;
  SourceLocation loc{};
  std::string phase; ///< "parse" | "compile" | "run"
};

class Driver {
public:
  Driver();
  /// Runs on @p core and @p vm, which the caller keeps: a core that holds the
  /// modules the programs import (module_host.hpp).
  Driver(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm);

  /// Compile a source string and start its generator. Replaces any
  /// program currently loaded.
  [[nodiscard]] std::expected<void, DriverError> start(std::string_view source);

  /// Resume the top-level generator once. nullopt is Icon failure — the
  /// sequence ran dry — not an error.
  [[nodiscard]] std::optional<zigzag::CellRef> resume();

  /// Why the last program stopped when it did not run dry: what a call into
  /// another language's module or a request to the host failed with. A program
  /// of Vicon alone that faults has simply failed, as before.
  [[nodiscard]] const std::optional<DriverError> &failure() const noexcept {
    return failure_;
  }

  /// Drive the generator to exhaustion, projecting each result to text
  /// through render() at the arena boundary. On a VM whose host offers no
  /// output, what the program writes goes to @p sink too, in its place among
  /// the results and without the new line that ends it. `cpp26::function_ref` because
  /// the sink is called and not kept (spec §8.2).
  Driver &every(gleditor::cpp26::function_ref<void(std::string_view)> sink);

  /// Convenience: compile and drive to exhaustion, collecting rendered
  /// results. A failing program yields an empty vector, not an error; one
  /// that stopped for failure()'s reason yields that.
  [[nodiscard]] std::expected<std::vector<std::string>, DriverError>
  runAll(std::string_view source);

  /// Render a result cell to text at the arena boundary.
  [[nodiscard]] std::string render(zigzag::CellRef cell) const;

  /// Render a DriverError as "vicon: line:col: Code: detail" (§8.3).
  [[nodiscard]] static std::string formatError(const DriverError &e);

  [[nodiscard]] zigzag::vortex::VortexCore &core() noexcept { return core_; }
  [[nodiscard]] zigzag::vortex::VortexVM &vm() noexcept { return vm_; }
  [[nodiscard]] zigzag::vortex::VortexStdLib &stdlib() noexcept {
    return compiler_.stdlib();
  }

private:
  struct Machine {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core{arena};
    zigzag::vortex::VortexVM vm{core};
  };
  /// Whether the program's cursor needs the VM's streams from its start: a
  /// call of an import passes its arguments in them, and a delayed expression
  /// holds what it captured in them.
  [[nodiscard]] bool ownsStreams() const {
    return program_.importing || program_.takesLazy;
  }

  /// The core and VM of a driver that was given none.
  std::unique_ptr<Machine> own_;
  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;
  Compiler compiler_;
  CompiledProgram program_{};
  std::optional<zigzag::CellRef> cursor_;
  std::optional<DriverError> failure_;
  bool started_{false};
  bool exhausted_{false};
};

} // namespace xanadu::vicon

#endif // COMMON_XANADU_VICON_DRIVER_HPP
