// P26/P27 coverage: epistemic ingestion bounds and first-class
// ZigZag primitives. File ingestion is capped at 64 MiB before any
// fuel is charged, no write primitive is registered, CLI arguments
// forward through setArgs into std:env/args, fuel is consumed via
// consumeWork, and make_cell/text_of/promote return real cells and
// std::optionals — never sentinels.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace zigzag::vortex;
using zigzag::CellRef;
using zigzag::noCell;

/// The entry cell exported as @p qualified ("std:<module>/<symbol>"), found
/// on the d.stdlib rank as a host would resolve it.
[[nodiscard]] std::optional<CellRef> resolveStd(const VortexCore &core,
                                                std::string_view qualified) {
  const auto slash = qualified.rfind('/');
  if (slash == std::string_view::npos) return std::nullopt;
  const auto module =
      zigzag::vortex::abi::findModuleByPath(core, qualified.substr(0, slash));
  const auto dims = zigzag::vortex::abi::findModuleDimensions(core);
  if (!module || !dims) return std::nullopt;
  const auto entry = zigzag::vortex::abi::resolveExport(
      core, *dims, *module, std::string(qualified.substr(slash + 1)));
  if (!entry) return std::nullopt;
  return *entry;
}

/// Whether @p path names a published module or one of its exports.
[[nodiscard]] bool has(const VortexCore &core, std::string_view path) {
  return path.contains('/')
             ? resolveStd(core, path).has_value()
             : zigzag::vortex::abi::findModuleByPath(core, path).has_value();
}

struct IngestHarness {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};
};

TEST(VagentIngestionTest, IoModuleRegistersNoWritePrimitive) {
  IngestHarness h;
  EXPECT_TRUE(has(h.core, "std:io"));
  EXPECT_TRUE(has(h.core, "std:io/read_file"));
  EXPECT_TRUE(has(h.core, "std:io/read_stdin"));
  EXPECT_TRUE(has(h.core, "std:io/print"));
  EXPECT_TRUE(has(h.core, "std:io/eprint"));

  // Disk writes are prohibited outright (V9): no plausible write
  // spelling resolves under std:io.
  for (const char *name : {"write_file", "write", "save", "store", "append",
                           "put", "create_file", "dump"}) {
    SCOPED_TRACE(name);
    EXPECT_FALSE(has(h.core, std::string("std:io/") + name));
    EXPECT_EQ(resolveStd(h.core, std::string("std:io/") + name), std::nullopt);
  }
}

TEST(VagentIngestionTest, ReadFileRefusesBeyond64MiBBeforeChargingFuel) {
  IngestHarness h;
  // Bound the work ledger so consumeWork is observable: the over-cap
  // refusal must not touch it, the under-cap read must charge bytes.
  h.arena.setExecutionLimits(1U << 20, 1U << 20, 1U << 20);
  const auto workBefore = h.arena.workRemaining();
  ASSERT_TRUE(workBefore.has_value());
  const auto dir   = std::filesystem::temp_directory_path();
  const auto big   = dir / "vagent_ingest_oversize.bin";
  const auto small = dir / "vagent_ingest_small.txt";

  // A sparse file: tellg reports the logical size, so one byte at the
  // 64 MiB boundary exercises the cap without writing 64 MiB.
  {
    std::ofstream out(big, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.is_open());
    out.seekp(64LL * 1024 * 1024);
    out.put('x');
  }
  {
    std::ofstream out(small, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.is_open());
    out << "ingested";
  }

  // Over the cap: refused before consumeWork — the arena's work ledger
  // is untouched by the attempt.
  EXPECT_EQ(h.stdlib.ioReadFile(big.string()), std::nullopt);
  EXPECT_EQ(h.arena.workRemaining(), workBefore);

  // Under the cap: the content arrives and fuel was charged for it —
  // one work unit per byte read.
  const auto content = h.stdlib.ioReadFile(small.string());
  ASSERT_TRUE(content.has_value());
  EXPECT_EQ(*content, "ingested");
  const auto workAfter = h.arena.workRemaining();
  ASSERT_TRUE(workAfter.has_value());
  EXPECT_EQ(*workBefore - *workAfter,
            static_cast<std::size_t>(content->size()));

  std::error_code ignored;
  std::filesystem::remove(big, ignored);
  std::filesystem::remove(small, ignored);
}

TEST(VagentIngestionTest, IngestFuelExhaustionRefusesRatherThanTruncates) {
  IngestHarness h;
  h.arena.setExecutionLimits(1000, 10, 10000);
  EXPECT_THROW({ (void)h.stdlib.ioReadFile("Makefile"); }, std::runtime_error);
}

TEST(VagentIngestionTest, CliArgsForwardThroughSetArgsIntoEnvArgs) {
  IngestHarness h;
  EXPECT_EQ(h.stdlib.envArgs(), std::nullopt);

  // apps/vagent/main.cpp forwards argv here — the same call shape.
  h.stdlib.setArgs({"main.vagent", "--port", "8080"});
  const auto head = h.stdlib.envArgs();
  ASSERT_TRUE(head.has_value());
  const auto vals = h.stdlib.listToVector(*head);
  ASSERT_EQ(vals.size(), 3U);
  EXPECT_EQ(vals[0], CellValue(std::string("main.vagent")));
  EXPECT_EQ(vals[1], CellValue(std::string("--port")));
  EXPECT_EQ(vals[2], CellValue(std::string("8080")));
}

TEST(VagentIngestionTest, ZigzagPrimitivesYieldRealCellsNotSentinels) {
  IngestHarness h;

  // make_cell/text_of round-trip on a real arena cell.
  const auto cell = h.stdlib.zzMakeCell("ingested fact");
  ASSERT_TRUE(cell.has_value());
  EXPECT_NE(*cell, noCell);
  EXPECT_TRUE(h.arena.contains(*cell));
  EXPECT_EQ(h.stdlib.zzTextOf(*cell), "ingested fact");

  // set_value writes typed bits the scalar readers see.
  ASSERT_TRUE(
      h.stdlib.zzSetValue(*cell, CellValue{static_cast<std::int64_t>(42)}));
  EXPECT_EQ(h.arena.asInt64(*cell), 42);

  // resolve_dim names real dimensions — "step" and "d.step" agree.
  const auto step = h.stdlib.zzResolveDim("d.step");
  ASSERT_TRUE(step.has_value());
  EXPECT_EQ(*step, h.core.dims().step);

  // promote without a bound store is an absent optional, never a
  // reserved sentinel value.
  EXPECT_EQ(h.stdlib.zzPromote(*cell, std::nullopt), std::nullopt);
}

} // namespace
