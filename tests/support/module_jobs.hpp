/**
 * @file module_jobs.hpp
 * @brief A fixture that runs source jobs, as a mesh worker does, over a
 *        snapshot of modules in any of the six languages.
 */
#pragma once

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/module_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "scratch_dir.hpp"

namespace zigzag::vortex::mesh {

inline constexpr EvaluationBudget kJobBudget{.maxCycles      = 10'000'000,
                                             .maxCells       = 1'000'000,
                                             .maxSolutions   = 100,
                                             .maxOutputBytes = 1'000'000};

/// One program and what it answers, or a part of the refusal it ends in.
struct Case {
  Frontend language;
  std::string_view program;
  std::string_view answers;
};

/// A job's snapshot: a store that holds modules built from source.
class ModuleJobs : public ::testing::Test {
protected:
  void SetUp() override {
    library_ = test_support::scratchDir("module-jobs") / "library";
    std::filesystem::create_directories(library_);
  }

  void add(const std::string_view name, const std::string_view source) const {
    std::ofstream(library_ / name) << source;
  }

  /// Files the module at @p path, and the ones it imports, in the snapshot.
  void file(const std::string &path) {
    auto host = xanadu::ModuleHost::open(
        {.files = {}, .libraries = {library_.string()}, .grants = {}},
        xanadu::EngineLimits{});
    ASSERT_TRUE(host) << host.error();
    const auto provided =
        (*host)->provide(xanadu::ModuleLanguage::Vicon,
                         "import \"" + path + "\" (any)\nany()\n");
    ASSERT_TRUE(provided) << provided.error();
    const auto &core = (*host)->worker().core;
    const auto dims  = abi::findModuleDimensions(core);
    ASSERT_TRUE(dims);
    for (const CellRef module :
         rankAfter(core.arena(), core.home(), core.dims().stdlib)) {
      const auto name = core.arena().textOf(module);
      if (std::ranges::contains(VortexStdLib::installerCatalog(), name,
                                &InstallerModuleRow::path))
        continue;
      const auto filed = abi::exportModule(core, module, store_, {});
      ASSERT_TRUE(filed) << name << ": " << filed.error().message;
      if (name == path) id_ = filed->id;
    }
    fold_ = std::make_unique<Manifold>(
        store_.rebuildManifold(store_.primaryCurrentVersion()));
  }

  /// The one value @p source answers on a worker over the snapshot, or why
  /// the job failed.
  [[nodiscard]] std::string
  ask(const Frontend frontend, const std::string &source,
      const EvaluationBudget budget = kJobBudget,
      const SourceRoutes &routes    = xanadu::frontend_runner::sourceRoutes()) {
    const auto answer =
        evaluate(routes, frontend, source, budget, fold_.get(), &store_, {});
    if (!answer) return "error: " + answer.error();
    const auto cells = readResultCells(*answer);
    if (!cells) return "unreadable: " + cells.error();
    std::string out;
    const auto &arena = answer->context->arena;
    // An array is one item, its elements along the axes the result names.
    std::vector<std::string> axes;
    for (auto axis = below(arena, answer->root, "d.mesh.axes"); axis;
         axis      = below(arena, *axis, "d.mesh.axes"))
      if (const auto dim = below(arena, *axis, "d.mesh.axis"))
        axes.emplace_back(arena.textOf(*dim));
    std::function<void(CellRef, std::size_t)> walk;
    walk = [&](const CellRef first, const std::size_t axis) -> void {
      if (axis == axes.size()) {
        if (!out.empty()) out += ' ';
        out += shown(arena, first);
        return;
      }
      for (std::optional<CellRef> item = first; item;
           item                        = below(arena, *item, axes[axis]))
        walk(*item, axis + 1);
    };
    for (const CellRef cell : *cells) walk(cell, 0);
    return out;
  }

  /// The programs' own ways to show a value, made one.
  static std::string plain(std::string shownText) {
    const auto replace = [&](const std::string_view from,
                             const std::string_view to) {
      for (auto at = shownText.find(from); at != std::string::npos;
           at      = shownText.find(from, at + to.size()))
        shownText.replace(at, from.size(), to);
    };
    replace("Cons(", ".(");
    replace("Nil", "[]");
    replace("got=", "");
    return shownText;
  }
  /// Runs every case; what it answers is plain()'s form.
  void expectAll(const std::span<const Case> cases) {
    for (const auto &each : cases)
      EXPECT_THAT(
          plain(ask(each.language, std::string{each.program})),
          each.answers.starts_with("error: ")
              ? testing::Matcher<std::string>(testing::AllOf(
                    testing::HasSubstr("error: "),
                    testing::HasSubstr(std::string{each.answers.substr(7)})))
              : testing::Matcher<std::string>(
                    testing::Eq(std::string{each.answers})))
          << each.program;
  }

  std::filesystem::path library_;
  xanadu::Store store_;
  std::unique_ptr<Manifold> fold_;
  std::optional<abi::ModuleId> id_;

private:
  static std::optional<CellRef> below(const ArenaManifold &arena,
                                      const CellRef from,
                                      const std::string_view name) {
    for (const auto &edge : arena.dimensionsOf(from))
      if (arena.textOf(edge.dim) == name && edge.pos != noCell) return edge.pos;
    return std::nullopt;
  }

  /// The value of an item as text: `f(1, 2)` for a term, a record's key and
  /// value for one that has a value of its own.
  static std::string shown(const ArenaManifold &arena, const CellRef cell) {
    const auto valueOf = [&](const CellRef record) -> std::string {
      const auto wrapper = below(arena, record, "d.mesh.value");
      const auto target =
          wrapper ? readOccurrenceTarget(arena, *wrapper)
                  : std::expected<CellRef, std::string>{std::unexpected("")};
      return target ? shown(arena, *target) : "nothing";
    };
    if (const auto number = arena.asInt64(cell)) return std::to_string(*number);
    if (const auto truth = arena.asBool(cell)) return *truth ? "true" : "false";
    if (const auto number = arena.asDouble(cell))
      return std::format("{}", *number);
    std::string out{arena.textOf(cell)};
    std::string arguments;
    for (auto record = below(arena, cell, "d.mesh.arguments"); record;
         record      = below(arena, *record, "d.mesh.arguments"))
      arguments += (arguments.empty() ? "" : ", ") + valueOf(*record);
    if (!arguments.empty()) return out + "(" + arguments + ")";
    // A solution shows as what it holds for the query's last variable.
    if (auto nested = below(arena, cell, "d.mesh.items")) {
      while (const auto next = below(arena, *nested, "d.mesh.items"))
        nested = next;
      const std::string binding = valueOf(*nested);
      return binding.substr(binding.find('=') + 1);
    }
    if (below(arena, cell, "d.mesh.value"))
      return (out.empty() ? "" : out + "=") + valueOf(cell);
    return out;
  }
};

} // namespace zigzag::vortex::mesh
