/**
 * @file session_module.cpp
 * @brief SessionModuleExporter (vortex-module-abi.md §11.1, §7.14).
 */
#include "common/xanadu/vql/session_module.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vql {

namespace abi = zigzag::vortex::abi;

SessionModuleExporter::SessionModuleExporter(abi::Context &context,
                                             abi::ModulePath path)
    : context_(&context), path_(std::move(path)) {}

SessionModuleExporter::~SessionModuleExporter() {
  if (snapshot_) std::ignore = context_->release(*snapshot_);
}

std::expected<abi::PublishResult, SessionExportError>
SessionModuleExporter::exportDefinitions(
    const std::unordered_map<std::string, DefDeclaration> &definitions) {
  // Name order, so equal definition sets compile to equal cells and so to
  // one ModuleId.
  QueryExpression query;
  query.defs.reserve(definitions.size());
  for (const auto &[name, definition] : definitions)
    query.defs.push_back(definition);
  std::ranges::sort(query.defs, {}, &DefDeclaration::name);
  CompilationOptions options;
  options.module =
      CompilationOptions::ModuleBuild{.path        = path_,
                                      .version     = std::to_string(++exports_),
                                      .definitions = {},
                                      .entry       = false};
  for (const auto &definition : query.defs)
    options.module->definitions.push_back(definition.name);

  // The module is compiled in an arena of its own, so a refusal leaves the
  // published generation as it was, and the context's arena receives only
  // the module's cells, which finish imports.
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  VQLCompiler compiler(core, vm);
  auto compiled = compiler.compile(query, options);
  if (!compiled.success)
    return std::unexpected(QueryError{
        .category = compiled.category.value_or(QueryErrorCategory::Unsupported),
        .message  = compiled.errorMessage,
        .limitKey = compiled.limitKey});

  // Retire before publish. A VQL module holds closure descriptors, which are
  // runtime objects a collection never moves (reclaim_roots.hpp), so the old
  // generation is freed only while nothing newer sits above it: it is
  // retired and collected first, and the new one is imported after.
  bool previousCollected = false;
  if (snapshot_)
    if (const auto old = context_->lookup(*snapshot_, path_)) {
      auto retired = context_->retire(*snapshot_, *old);
      if (!retired) return std::unexpected(std::move(retired.error()));
      std::ignore = context_->release(*std::exchange(snapshot_, *retired));
      const auto before = context_->retention();
      // Publishing nothing is a forced collection over the retired set.
      auto swept = context_->publish(snapshot_, {}, {});
      if (!swept) return std::unexpected(std::move(swept.error()));
      std::ignore = context_->release(*std::exchange(snapshot_, swept->set));
      const auto after = context_->retention();
      previousCollected =
          after.regions < before.regions && after.declines == before.declines;
    }

  // A refusal from here on leaves the path empty; finish refuses only a
  // module the compiler should not have written.
  auto made = compiled.module.value().finish(*context_, {});
  if (!made) return std::unexpected(std::move(made.error()));
  const std::array modules{*made};
  // The publication consumes the held snapshot as its base once its
  // arguments are valid (§7.14), so the exporter holds a snapshot again only
  // when it succeeds. A refusal before that leaves the base registered,
  // which the release frees; after it, the release is a harmless
  // InvalidHandle.
  const auto base = std::exchange(snapshot_, std::nullopt);
  auto published =
      context_->publish(base, modules, {.replaceExistingPath = true});
  std::ignore = context_->release(*made);
  if (!published) {
    if (base) std::ignore = context_->release(*base);
    return std::unexpected(std::move(published.error()));
  }
  snapshot_ = published->set;
  return abi::PublishResult{.set                    = published->set,
                            .oldGenerationCollected = previousCollected};
}

} // namespace xanadu::vql
