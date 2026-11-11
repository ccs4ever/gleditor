/**
 * @file vagent_stdlib_image_test.cpp
 * @brief Vagent stdlib-source parity (invariant 5).
 *
 * A `.vagent` program must behave identically whether its standard library
 * arrives from the prebuilt OSMIC image (`StdlibMode::Image`), the
 * image-then-C++ fallback (`StdlibMode::ImageThenCpp`), or the C++
 * bootstrap alone (`StdlibMode::Cpp`). The surface this test pins is the
 * promote → fold → fresh-context rebind path: `lowerProgram` roots the
 * image at `core.home()` (decls.cpp), so `seedProgramImage` promotes the
 * whole arena — `stdlib.image` record, `ops` enumeration and every
 * routine `d.params` signature included — into the lineage fold. The
 * fresh `WorkerContext` then finds a valid record (`present()`) and must
 * rebind it, not graft or bootstrap a second copy.
 *
 * The image is generated hermetically into a temp dir (the
 * StdlibImageLoaderTest pattern) so the graft path exercises the same
 * manifest shape the shipped `assets/vortex-stdlib` image carries.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vortex/stdlib_image.hpp"
#include "common/xanadu/vortex/stdlib_image_format.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::noCell;
using zigzag::vortex::CellValue;
using zigzag::vortex::resetStdlibPolicyForTesting;
using zigzag::vortex::setStdlibImageDir;
using zigzag::vortex::setStdlibLocalImage;
using zigzag::vortex::setStdlibSource;
using zigzag::vortex::StdlibMode;
using zigzag::vortex::stdlibModeName;
using zigzag::vortex::WorkerContext;

/// A program that lowers cleanly and gives the agent a lifecycle event —
/// the same shape `vagent run` drives end to end.
constexpr std::string_view kProgram = "module demo\n"
                                      "event Ready\n"
                                      "agent A {\n"
                                      "  on Initialize { emit Ready{} }\n"
                                      "  on Ready { }\n"
                                      "}\n";

/// What one stdlib source produces after the full
/// compile → lower → seed → fold → rebind cycle. Plain data so the three
/// mode runs compare field-for-field.
struct ModeOutcome {
  bool seeded{false};
  bool recordPromoted{false};
  bool rebound{false};
  bool hasClamp{false};
  std::vector<std::string> modules;
  std::vector<CellValue> clampHi;
  std::vector<CellValue> clampLo;
  std::size_t clampInputs{0};
  std::size_t clampOutputs{0};
};

/// Whether the rebuilt fold carries a `stdlib.image` record on home's
/// +d.vars rank — the `present()` precondition that makes the fresh
/// context's ensureStdlib take the rebind arm rather than grafting or
/// bootstrapping a second copy.
bool foldHasStdlibImageRecord(const zigzag::Manifold &fold,
                              const xanadu::Store &store) {
  const auto home = fold.home();
  const auto vars = fold.dimensionNamed("d.vars", store);
  if (!home || !vars) return false;
  for (const CellRef cell : zigzag::rankAfter(fold, *home, *vars))
    if (fold.textOf(cell, store) == "stdlib.image") return true;
  return false;
}

class VagentStdlibImageTest : public ::testing::Test {
protected:
  void SetUp() override {
    resetStdlibPolicyForTesting();
    setStdlibLocalImage(false);
    // Generate under Cpp so the image bytes are deterministic regardless
    // of the mode each parity run then selects.
    setStdlibSource(StdlibMode::Cpp);
    dir_ = std::filesystem::temp_directory_path() /
           ("vagent_stdlib_image_" +
            std::to_string(nextId_.fetch_add(1, std::memory_order_relaxed)));
    std::filesystem::create_directories(dir_);
    ASSERT_NO_FATAL_FAILURE(generateImage());
  }

  void TearDown() override {
    resetStdlibPolicyForTesting();
    std::error_code ignored;
    std::filesystem::remove_all(dir_, ignored);
  }

  /// Export a fresh stdlib image into `dir_` — the on-disk layout
  /// `openStdlibImage` reads back (permascroll + store segment).
  void generateImage() {
    permascroll_.reset();
    std::error_code ignored;
    std::filesystem::remove_all(dir_ / "permascroll", ignored);
    std::filesystem::remove_all(dir_ / "store", ignored);
    const auto permaDir = dir_ / "permascroll";
    xanadu::UserPermascroll::Config config;
    config.storageDir = permaDir;
    permascroll_ = std::make_shared<xanadu::UserPermascroll>(std::move(config));
    xanadu::Store store{permascroll_};
    ArenaManifold arena;
    zigzag::vortex::VortexCore core{arena};
    zigzag::vortex::VortexVM vm{core};
    zigzag::vortex::VortexStdLib stdlib{core, vm};
    const auto exported =
        stdlib.exportImageToStore(store, zigzag::vortex::kStdlibContentVersion);
    ASSERT_TRUE(exported) << (exported ? "" : exported.error());
    store.save((dir_ / "store").string());
    ASSERT_TRUE(permascroll_->flush());
  }

  /// One full vagent image cycle under @p mode, returning the observable
  /// stdlib surface the fresh (rebound) context exposes.
  ModeOutcome runUnder(const StdlibMode mode) {
    ModeOutcome out;
    resetStdlibPolicyForTesting();
    setStdlibSource(mode);
    setStdlibImageDir(dir_);
    setStdlibLocalImage(false);

    // mint/file → fold → pin/inject: the compile context resolves the
    // filed vocabulary, and its Automatic stdlib grafts (image modes) or
    // bootstraps (Cpp) — either way `markImageRecordPositionRefs` has run
    // before the promote below.
    xanadu::Store lineage;
    ArenaManifold stage;
    auto filed = xanadu::vagent::fileDimensionVocabulary(lineage, stage, {});
    if (!filed) return out;
    WorkerContext compile{&filed->fold, &lineage};

    auto artifacts = xanadu::vagent::compileArtifacts(kProgram);
    if (!artifacts) return out;
    auto image = xanadu::vagent::lowerProgram(
        artifacts->program, compile.core, compile.vm, {}, &artifacts->expansion,
        &artifacts->fragmentInfo);
    if (!image) return out;

    // programRoot is core.home(), so this promote carries the whole arena
    // — stdlib.image record, ops enumeration, d.params signatures — into
    // the fold the actor context is about to rebind.
    auto seeded = xanadu::vagent::seedProgramImage(lineage, compile.arena,
                                                   image->programRoot);
    if (!seeded) return out;
    out.seeded = true;

    auto fold = std::make_unique<zigzag::Manifold>(
        lineage.rebuildManifold(seeded->version));
    out.recordPromoted = foldHasStdlibImageRecord(*fold, lineage);
    // present() is true on this fold, so ensureStdlib takes the rebind
    // arm — the path the image-parity fix repairs.
    WorkerContext actor{fold.get(), &lineage};
    out.rebound = actor.stdlib.has("std:math/clamp");

    out.modules = actor.stdlib.modules();
    std::sort(out.modules.begin(), out.modules.end());
    if (const auto entry = actor.stdlib.resolve("std:math/clamp")) {
      out.hasClamp     = true;
      out.clampInputs  = actor.stdlib.routineInputs(*entry).size();
      out.clampOutputs = actor.stdlib.routineOutputs(*entry).size();
    }
    out.clampHi =
        actor.stdlib.call("std:math/clamp", {std::int64_t{150}, std::int64_t{0},
                                             std::int64_t{100}});
    out.clampLo =
        actor.stdlib.call("std:math/clamp", {std::int64_t{-7}, std::int64_t{0},
                                             std::int64_t{100}});
    return out;
  }

  static std::atomic<std::uint64_t> nextId_;
  std::filesystem::path dir_;
  std::shared_ptr<xanadu::UserPermascroll> permascroll_;
};

std::atomic<std::uint64_t> VagentStdlibImageTest::nextId_{0};

void expectOutcomeValid(const ModeOutcome &out, const std::string_view mode) {
  SCOPED_TRACE(mode);
  EXPECT_TRUE(out.seeded) << "seedProgramImage refused";
  EXPECT_TRUE(out.recordPromoted)
      << "stdlib.image record did not reach the fold — rebind arm untested";
  EXPECT_TRUE(out.rebound) << "rebind left std:math/clamp unresolved";
  EXPECT_TRUE(out.hasClamp) << "resolve(std:math/clamp) failed";
  EXPECT_FALSE(out.modules.empty()) << "stdlib bound no modules";
  EXPECT_GT(out.clampInputs, 0U) << "clamp signature has no inputs";
  EXPECT_GT(out.clampOutputs, 0U) << "clamp signature has no outputs";
  EXPECT_EQ(out.clampHi, (std::vector<CellValue>{std::int64_t{100}}))
      << "clamp(150,0,100)";
  EXPECT_EQ(out.clampLo, (std::vector<CellValue>{std::int64_t{0}}))
      << "clamp(-7,0,100)";
}

TEST_F(VagentStdlibImageTest, ProgramImageRebindsIdenticallyAcrossStdlibModes) {
  const std::vector<StdlibMode> modes{
      StdlibMode::Image, StdlibMode::ImageThenCpp, StdlibMode::Cpp};
  std::vector<ModeOutcome> outcomes;
  outcomes.reserve(modes.size());
  for (const auto mode : modes) {
    outcomes.push_back(runUnder(mode));
    expectOutcomeValid(outcomes.back(), stdlibModeName(mode));
  }

  // Parity: the observable stdlib surface is identical whichever source
  // produced it — same module set, same routine signatures, same results.
  const ModeOutcome &image = outcomes[0];
  for (std::size_t i = 1; i < outcomes.size(); ++i) {
    SCOPED_TRACE("mode index " + std::to_string(i));
    EXPECT_EQ(outcomes[i].modules, image.modules);
    EXPECT_EQ(outcomes[i].clampHi, image.clampHi);
    EXPECT_EQ(outcomes[i].clampLo, image.clampLo);
    EXPECT_EQ(outcomes[i].clampInputs, image.clampInputs);
    EXPECT_EQ(outcomes[i].clampOutputs, image.clampOutputs);
  }
}

} // namespace
