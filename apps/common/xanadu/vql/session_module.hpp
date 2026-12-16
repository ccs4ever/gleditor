/**
 * @file session_module.hpp
 * @brief A VQL session's definitions exported as one module
 *        (vortex-module-abi.md §11.1, §7.14).
 *
 * Interactive use publishes nothing: a query compiles against the session's
 * definition map, which overwrites by name (VQLEngine::publishUserDefs). An
 * export builds one module from the definitions current at that moment, with
 * no dependency on an earlier export, and publishes it at a fixed path.
 *
 * Retire before publish: a VQL module holds closure descriptors, runtime
 * objects that a collection never moves, so an old generation can be freed
 * only while no newer cell sits above it. Each export compiles in an arena
 * of its own, then retires the previous generation and collects, and only
 * then imports and publishes the new one. An arena that exports and replaces
 * repeatedly so stays flat. A host that keeps an instance or a callable of an
 * old generation keeps that generation live, one per export, until it
 * releases it.
 */
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vql/ast.hpp"
#include "common/xanadu/vql/query_error.hpp"

namespace xanadu::vql {

/// A compile refusal of a definition, or the module ABI's fault.
using SessionExportError = std::variant<QueryError, zigzag::vortex::abi::Fault>;

class SessionModuleExporter {
public:
  /// Exports into @p context, which outlives the exporter, at @p path.
  SessionModuleExporter(zigzag::vortex::abi::Context &context,
                        zigzag::vortex::abi::ModulePath path);
  SessionModuleExporter(const SessionModuleExporter &)            = delete;
  SessionModuleExporter &operator=(const SessionModuleExporter &) = delete;
  /// Releases the snapshot it holds.
  ~SessionModuleExporter();

  /// Compiles every one of @p definitions as one module, each a Generator
  /// export under its name, and publishes it in place of the previous
  /// export. A definition that is not frame-eligible and closed refuses the
  /// whole export by name before anything in the context changes.
  /// PublishResult::oldGenerationCollected says whether the previous
  /// generation was freed. After a refusal of the context (not of the
  /// compiler) the path may be empty and the exporter holds no snapshot.
  [[nodiscard]] std::expected<zigzag::vortex::abi::PublishResult,
                              SessionExportError>
  exportDefinitions(
      const std::unordered_map<std::string, DefDeclaration> &definitions);

  /// The set the last export published, which the next one consumes. A
  /// caller resolves and instantiates in it, but must not release it.
  [[nodiscard]] std::optional<zigzag::vortex::abi::ModuleSetHandle>
  snapshot() const noexcept {
    return snapshot_;
  }
  [[nodiscard]] const zigzag::vortex::abi::ModulePath &path() const noexcept {
    return path_;
  }

private:
  zigzag::vortex::abi::Context *context_;
  zigzag::vortex::abi::ModulePath path_;
  std::optional<zigzag::vortex::abi::ModuleSetHandle> snapshot_;
  std::uint64_t exports_{0};
};

} // namespace xanadu::vql
