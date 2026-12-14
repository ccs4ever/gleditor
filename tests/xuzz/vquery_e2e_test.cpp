/**
 * @file vquery_e2e_test.cpp
 * @brief End-to-end CLI integration test suite for the VQL query runner
 * (vquery).
 *
 * Tests CLI argument handling, multi-store loading, ##NAME resolution,
 * on-the-fly Vortex compilation, in-place store edits, and output store
 * creation.
 */
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"

namespace {

namespace fs = std::filesystem;

struct ProcessResult {
  int exitCode{0};
  std::string output;
};

ProcessResult runVQuery(const std::string &args,
                        const std::string &binary = "./build/vquery") {
  if (!fs::exists(binary)) {
    return {-1, "vquery binary not found at " + binary};
  }

  std::string cmd =
      "SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy "
      "LIBGL_ALWAYS_SOFTWARE=1 XDG_DATA_HOME=" +
      fs::current_path().string() +
      "/build/xdg/data XDG_CONFIG_HOME=" + fs::current_path().string() +
      "/build/xdg/config XDG_CACHE_HOME=" + fs::current_path().string() +
      "/build/xdg/cache " + binary + " " + args + " 2>&1";

  FILE *pipe = popen(cmd.c_str(), "r");
  if (!pipe) {
    return {-1, "Failed to popen: " + cmd};
  }

  char buffer[512];
  std::string out;
  while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
    out += buffer;
  }
  int status = pclose(pipe);
  int code   = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return {code, out};
}

class VQueryE2ETest : public ::testing::Test {
protected:
  void SetUp() override {
    testDir = test_support::scratchRoot() /
              ("vquery_test_" + std::to_string(std::rand()));
    fs::create_directories(testDir);
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(testDir, ec);
  }

  fs::path testDir;
};

TEST_F(VQueryE2ETest, HelpFlag) {
  auto res = runVQuery("--help");
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("Usage: vquery"), std::string::npos);
  EXPECT_NE(res.output.find("--engine"), std::string::npos);
  EXPECT_NE(res.output.find("--output-store"), std::string::npos);
}

TEST_F(VQueryE2ETest, ReplKeepsCompiledClosureBindingsAcrossQueries) {
  const auto input = testDir / "closure-session.vql";
  {
    std::ofstream script(input);
    script
        << R"(let $owned := string(9007199254740993); let $f := \($x) $owned; return ##)"
        << '\n'
        << "return ##/$f\n:quit\n";
  }
  const auto result = runVQuery("--engine vortex < '" + input.string() + "'");
  ASSERT_EQ(result.exitCode, 0) << result.output;
  EXPECT_EQ(result.output.find("Query failed:"), std::string::npos)
      << result.output;
  EXPECT_NE(result.output.find("9007199254740993"), std::string::npos)
      << result.output;
}

// vqueryc writes a module to a store: the selected def and the query as
// main, compiled over the store so the query's home is the store's own.
TEST_F(VQueryE2ETest, VquerycExportsAModuleToAStore) {
  const auto out = testDir / "module_store";
  const auto res = runVQuery(
      "--module lib:e2e --export add --export-main -o \"" + out.string() +
          "\" -e 'def pure add($a: Int, $b: Int): Int := $a + $b; "
          "##/d.step%\"x\"'",
      "./build/vqueryc");
  ASSERT_EQ(res.exitCode, 0) << res.output;
  EXPECT_TRUE(fs::exists(out / "ops.nodes"));
  // A store holds decisions and no primedia, and the CLI's permascroll ends
  // with its process, so this reader loads the decisions but cannot read the
  // d.stdlib name; VQLCompilerTest.ExportToStorePersistence reads the module
  // rank in-process.
  xanadu::Store store(std::make_shared<xanadu::UserPermascroll>());
  EXPECT_NO_THROW(store.load(out.string()));
  EXPECT_TRUE(store.homeCell().has_value());
}

TEST_F(VQueryE2ETest, VquerycRefusesANonExportableDefByName) {
  const auto res =
      runVQuery("--module lib:e2e --export w -e 'def weave w($n) := $n; ##'",
                "./build/vqueryc");
  EXPECT_NE(res.exitCode, 0);
  EXPECT_NE(res.output.find("def w is not exportable: weave definitions are "
                            "not reusable frame candidates"),
            std::string::npos)
      << res.output;
}

TEST_F(VQueryE2ETest, DirectEvaluationBasic) {
  auto res = runVQuery("-e \"##\" --format cells");
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("[#"), std::string::npos);
}

TEST_F(VQueryE2ETest, OnTheFlyVortexCompilation) {
  const auto res = runVQuery("-f tests/samples/vql/conformance/create_rank.vql "
                             "--engine vortex --dump-asm --format text");
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("#RANK_BEGIN"), std::string::npos);
  EXPECT_NE(res.output.find("#MINT_CELL"), std::string::npos);
  EXPECT_NE(res.output.find("#HALT"), std::string::npos);
  EXPECT_TRUE(res.output.ends_with("Alpha\nBeta\n")) << res.output;
}

// Whole-rank traversal used to be refused; it is lowered now, so the query is
// held to its answer: the two cells the weave minted, in rank order.
TEST_F(VQueryE2ETest, VortexLowersWholeRankTraversal) {
  const auto rank = runVQuery("-e 'weave { ##/+d.items%\"A\"%\"B\" }; "
                              "##/+d.items' --engine vortex --format text");
  EXPECT_EQ(rank.exitCode, 0) << rank.output;
  EXPECT_EQ(rank.output, "A\nB\n");
}

// A store holding documents and a slice keeps its text branches and its
// structure on different lines of descent; the in-place write must chain from
// the structure head instead of aborting on the greatest text version.
TEST_F(VQueryE2ETest, InPlaceWriteIntoAStoreWithDocumentsAndASliceSucceeds) {
  const fs::path store  = testDir / "store";
  const fs::path scroll = testDir / "permascroll";
  fs::copy("tests/samples/xudu/core_hypertext/unified_store", store,
           fs::copy_options::recursive);
  fs::copy("tests/samples/xudu/permascroll", scroll,
           fs::copy_options::recursive);
  const auto res =
      runVQuery("'" + store.string() + "' --permascroll '" + scroll.string() +
                "' --in-place -e '##/+d.c%\"a\"'");
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("Wrote"), std::string::npos) << res.output;

  // The written cells must be reachable from the existing home cell when the
  // store is opened again, not merely present in it.
  const auto again = runVQuery("'" + store.string() + "' --permascroll '" +
                               scroll.string() + "' -e '##/+d.c'");
  EXPECT_EQ(again.exitCode, 0) << again.output;
  EXPECT_NE(again.output.find("a"), std::string::npos) << again.output;
}

TEST_F(VQueryE2ETest, VortexRefusesUnimplementedSemantics) {
  const auto source = runVQuery("-e 'topic(\"missing\")' --engine vortex");
  EXPECT_EQ(source.exitCode, 1) << source.output;
  EXPECT_NE(source.output.find("store generator"), std::string::npos);
}

TEST_F(VQueryE2ETest, AsciiVisualizationMode) {
  auto res = runVQuery("-e \"##\" --ascii");
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("=== VQL Query Results"), std::string::npos);
}

TEST_F(VQueryE2ETest, CompiledValueResultsRenderContentRatherThanSlotIds) {
  const auto result =
      runVQuery(R"(--engine vortex --eval '%"before"/value("after")/value()')");
  EXPECT_EQ(result.exitCode, 0) << result.output;
  EXPECT_EQ(result.output, "after\n");
}

TEST_F(VQueryE2ETest, CompiledSliceReadsDoNotChangeTheSource) {
  const auto result = runVQuery(
      R"(--engine vortex --eval 'let $item := %"abcdef"; $item.[1, 2]; $item/value()')");
  EXPECT_EQ(result.exitCode, 0) << result.output;
  EXPECT_EQ(result.output, "abcdef\n");
}

TEST_F(VQueryE2ETest, TypedDefinitionsAndReturnErrorsHaveBackendParity) {
  for (const auto mode : {"vortex"}) {
    SCOPED_TRACE(mode);
    const auto success =
        runVQuery(std::string("--engine ") + mode +
                  R"( --eval 'def identity($x: Int): Int := $x; identity(7)')");
    EXPECT_EQ(success.exitCode, 0) << success.output;
    EXPECT_EQ(success.output, "7\n");
    const auto failure =
        runVQuery(std::string("--engine ") + mode +
                  R"( --eval 'def broken($x: Int): String := $x; broken(7)')");
    EXPECT_NE(failure.exitCode, 0);
    EXPECT_EQ(
        failure.output,
        "Query failed: broken() returned a value outside its declared type\n");
  }
}

TEST_F(VQueryE2ETest, TypedVariadicCallsPreserveOrderAndRejectLateMismatch) {
  for (const auto mode : {"vortex"}) {
    SCOPED_TRACE(mode);
    const auto success = runVQuery(
        std::string("--engine ") + mode +
        R"( --eval 'def collect(...$rest: Int): Stream<Int> := $rest; collect(7, 9, 7)')");
    EXPECT_EQ(success.exitCode, 0) << success.output;
    EXPECT_EQ(success.output, "7\n9\n7\n");

    const auto mismatch = runVQuery(
        std::string("--engine ") + mode +
        R"( --eval 'def collect(...$rest: Int): Stream<Int> := $rest; collect(7, 9, "bad")')");
    EXPECT_EQ(mismatch.exitCode, 0) << mismatch.output;
    EXPECT_TRUE(mismatch.output.empty()) << mismatch.output;
  }
}

TEST_F(VQueryE2ETest, RuntimeRankTypedFilterHasBackendParity) {
  for (const auto mode : {"vortex"}) {
    const auto result = runVQuery(
        std::string("--engine ") + mode +
        R"( --eval 'def identity($x: Int): Int := $x; let $p := %"paper"; $p/d.items%"7"%"bad"%"9"; $p/d.items/identity()')");
    EXPECT_EQ(result.exitCode, 0) << result.output;
    EXPECT_EQ(result.output, "7\n9\n");
  }
}

TEST_F(VQueryE2ETest, RuntimeEndpointAndAppendHaveBackendParity) {
  for (const auto mode : {"vortex"}) {
    const auto result = runVQuery(
        std::string("--engine ") + mode +
        R"( --eval 'let $p := %"paper"; $p/d.items%"7"%"9"; $p/d.items%"11"; $p/d.items::tail')");
    EXPECT_EQ(result.exitCode, 0) << result.output;
    EXPECT_EQ(result.output, "11\n");
  }
}

TEST_F(VQueryE2ETest, DecoratedFunctorCaptureSurvivesRebinding) {
  for (const auto mode : {"vortex"}) {
    const auto result = runVQuery(
        std::string("--engine ") + mode +
        R"( --eval 'let $f := /d.items; let $g := /$f>[. != "bad"][-1]; let $f := /d.absent; let $p := %"paper"; $p/d.items%"7"%"bad"%"9"; $p/$g')");
    EXPECT_EQ(result.exitCode, 0) << result.output;
    EXPECT_EQ(result.output, "9\n");
  }
}

TEST_F(VQueryE2ETest, MultiStoreNamedResolution) {
  fs::path storeA = "tests/samples/xudu/core_hypertext/xanadoc_a";
  fs::path storeB = "tests/samples/xudu/core_hypertext/xanadoc_b";

  if (!fs::exists(storeA) || !fs::exists(storeB)) {
    GTEST_SKIP() << "Sample fixtures not present";
  }

  for (const auto mode : {"vortex"}) {
    const auto named =
        runVQuery(std::string("--engine ") + mode + " " + storeA.string() +
                  " " + storeB.string() + " -e \"##xanadoc_b/d.name\"");
    EXPECT_EQ(named.exitCode, 0) << named.output;
    EXPECT_NE(named.output.find("xanadoc_b"), std::string::npos);
  }

  // 1. Query name of store B
  std::string argsName =
      storeA.string() + " " + storeB.string() + " -e \"##xanadoc_b/d.name\"";
  auto resName = runVQuery(argsName);
  EXPECT_EQ(resName.exitCode, 0) << resName.output;
  EXPECT_NE(resName.output.find("xanadoc_b"), std::string::npos);

  // 2. Query role of store B (should be library)
  std::string argsRoleB =
      storeA.string() + " " + storeB.string() + " -e \"##xanadoc_b/d.role\"";
  auto resRoleB = runVQuery(argsRoleB);
  EXPECT_EQ(resRoleB.exitCode, 0) << resRoleB.output;
  EXPECT_NE(resRoleB.output.find("library"), std::string::npos);

  // 3. Query role of store A (should be primary)
  std::string argsRoleA =
      storeA.string() + " " + storeB.string() + " -e \"##xanadoc_a/d.role\"";
  auto resRoleA = runVQuery(argsRoleA);
  EXPECT_EQ(resRoleA.exitCode, 0) << resRoleA.output;
  EXPECT_NE(resRoleA.output.find("primary"), std::string::npos);
}

TEST_F(VQueryE2ETest, OutputStoreCreation) {
  fs::path outStorePath = testDir / "result_store";

  auto res =
      runVQuery("-e \"##/d.step%'CreatedCell'\" -o " + outStorePath.string());
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("Result store written to:"), std::string::npos);

  // Verify store directory was created and contains valid ops.nodes
  EXPECT_TRUE(fs::exists(outStorePath / "ops.nodes"));

  // Verify store can be loaded by xanadu::Store
  auto perma = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(perma);
  EXPECT_NO_THROW(store.load(outStorePath.string()));
  EXPECT_FALSE(store.primaryCurrentVersion().isZero());
}

// A named permascroll that is not there answered every query blank and
// exited 0, and opening it created it.
TEST_F(VQueryE2ETest, AMissingPermascrollIsRefused) {
  const auto missing = testDir / "no-such-permascroll";
  auto res = runVQuery("--permascroll " + missing.string() + " -e \"##\"");
  EXPECT_EQ(res.exitCode, 1) << res.output;
  EXPECT_NE(res.output.find("no permascroll at"), std::string::npos)
      << res.output;
  EXPECT_FALSE(fs::exists(missing));
}

TEST_F(VQueryE2ETest, InPlaceStoreMutation) {
  fs::path sampleSrc = "tests/samples/xudu/core_hypertext/xanadoc_a";
  if (!fs::exists(sampleSrc)) {
    GTEST_SKIP() << "Sample fixture xanadoc_a not present";
  }

  fs::path copyStore = testDir / "inplace_store";
  fs::copy(sampleSrc, copyStore, fs::copy_options::recursive);

  const auto opsBefore = [&] {
    xanadu::Store before(std::make_shared<xanadu::UserPermascroll>());
    before.load(copyStore.string());
    return before.opCount();
  }();

  // The create mints a cell, which in place writes into the store itself;
  // a query that only read would say there was nothing to write.
  auto res = runVQuery(copyStore.string() +
                       " -e \"##/d.mutated%'CellData'\" --in-place");
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("Wrote "), std::string::npos) << res.output;

  // Load and verify store is valid, and holds what was written
  auto perma = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(perma);
  EXPECT_NO_THROW(store.load(copyStore.string()));
  EXPECT_GT(store.opCount(), opsBefore);
}

TEST_F(VQueryE2ETest, QueryFileExecution) {
  fs::path qFile = testDir / "query.vql";
  {
    std::ofstream ofs(qFile);
    ofs << "##/d.test%'FromVQLFile'\n";
  }

  auto res = runVQuery("-f " + qFile.string());
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("FromVQLFile"), std::string::npos);
}

TEST_F(VQueryE2ETest, CellConnectionViewMode) {
  auto res = runVQuery("-e \"##/d.1%hello%world/d.2%bar!both\" --view");
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("=== Xanadu Zigzag Cell Connection View ==="),
            std::string::npos);
  EXPECT_NE(res.output.find("Viewing Dimensions: [X] d.1  [Y] d.2  [Z] d.3"),
            std::string::npos);
  EXPECT_NE(res.output.find("Result Set: 4 cells"), std::string::npos);
  EXPECT_NE(res.output.find("[2D Spatial Lattice Projection]"),
            std::string::npos);
  EXPECT_NE(res.output.find("+d.1"), std::string::npos);
  EXPECT_NE(res.output.find("+d.2"), std::string::npos);
  EXPECT_NE(res.output.find("--- Cell Link Topology Roster ---"),
            std::string::npos);
  EXPECT_NE(res.output.find("hello"), std::string::npos);
  EXPECT_NE(res.output.find("world"), std::string::npos);
  EXPECT_NE(res.output.find("bar"), std::string::npos);
}

TEST_F(VQueryE2ETest, CellConnectionCustomDimensions) {
  auto res =
      runVQuery("-e \"##/d.1%hello%world/d.2%bar!both\" --grid --dims d.2,d.1");
  EXPECT_EQ(res.exitCode, 0) << res.output;
  EXPECT_NE(res.output.find("=== Xanadu Zigzag Cell Connection View ==="),
            std::string::npos);
  EXPECT_NE(res.output.find("Viewing Dimensions: [X] d.2  [Y] d.1"),
            std::string::npos);
  EXPECT_NE(res.output.find("Result Set: 4 cells"), std::string::npos);
  EXPECT_NE(res.output.find("+d.2"), std::string::npos);
  EXPECT_NE(res.output.find("+d.1"), std::string::npos);
}

} // namespace

TEST_F(VQueryE2ETest, DefaultVmExecutesForContractsAndRuntimeFiltering) {
  const auto result = runVQuery(
      R"(--eval 'let $p := %"paper"; $p/d.items%"7"%"bad"%"9"; $p/d.items/d.tag%"present"/d.label%"marker"; for { .: $item: Int } in $p/d.items[{+d.tag: "present", +d.tag: {+d.label: "marker"}, !d.hidden}] where $item != 9.0 return $item')");
  ASSERT_EQ(result.exitCode, 0) << result.output;
  EXPECT_EQ(result.output, "7\n");
}
