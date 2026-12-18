/**
 * @file xudu_dump_test.cpp
 * @brief The tool that reads a store without the loader's help.
 *
 * R11 lets a format stop being human-readable on the condition that a tool can
 * show it. The condition is not met by a tool that renders a *healthy* store:
 * the case it exists for is one the loader refuses, which is why the second
 * test here is the one that matters. See design R11 and migration step 9.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/binary_ops.hpp"
#include "common/xanadu/compact_op.hpp"
#include "common/xanadu/segmented_ops_spool.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/store_tables.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace {

namespace fs = std::filesystem;
using xanadu::CompactOpNode;
using xanadu::MicroversionId;
using xanadu::Store;
using zigzag::DimVector;

struct Run {
  int exitCode{-1};
  std::string output;
};

Run runDump(const std::string &args) {
  const std::string cmd = "./build/xudu-dump " + args + " 2>&1";
  Run result;
  FILE *const pipe = popen(cmd.c_str(), "r");
  if (nullptr == pipe) {
    return result;
  }
  std::array<char, 512> buffer{};
  while (nullptr != fgets(buffer.data(), buffer.size(), pipe)) {
    result.output += buffer.data();
  }
  const int status = pclose(pipe);
  result.exitCode  = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return result;
}

fs::path scratch(const std::string &name) {
  const auto dir = test_support::scratchRoot() / ("xudu_dump_" + name);
  fs::remove_all(dir);
  fs::create_directories(dir);
  return dir;
}

/// A store and the permascroll its operations name.
///
/// Two directories, because that is what they are: a store is an edit decision
/// list holding no primedia, and the content it points into belongs to the
/// author rather than to any one of their documents. The tool has to be told
/// both, which is what --permascroll is for -- and which is why every dump
/// below goes through args() rather than naming the store alone.
struct Sample {
  fs::path store;
  fs::path permascroll;

  [[nodiscard]] std::string args() const {
    return "--permascroll=" + permascroll.string() + " " + store.string();
  }
  [[nodiscard]] std::shared_ptr<xanadu::UserPermascroll> scroll() const {
    xanadu::UserPermascroll::Config config;
    config.storageDir = permascroll;
    return std::make_shared<xanadu::UserPermascroll>(std::move(config));
  }
};

/// A store with a branch in it, saved, beside a permascroll holding its text.
Sample savedStore(const fs::path &root) {
  const Sample sample{root / "store", root / "permascroll"};
  Store store(sample.scroll());
  const auto one = store.insert(MicroversionId{}, 0, "hello");
  const auto two = store.insert(one, 5, " world");
  std::ignore    = store.erase(two, 0, 1);
  std::ignore    = store.insert(one, 5, " there");
  store.save(sample.store.string());
  return sample;
}

class XuduDumpTest : public ::testing::Test {
protected:
  void SetUp() override {
    if (!fs::exists("./build/xudu-dump")) {
      GTEST_SKIP() << "xudu-dump not built; run make -j$(nproc) xudu-dump";
    }
  }
};

TEST_F(XuduDumpTest, aHealthyStoreRendersEveryOperationAndWhatItSays) {
  const auto sample = savedStore(scratch("healthy"));

  const auto run = runDump(sample.args());
  EXPECT_EQ(run.exitCode, 0) << run.output;

  // The header, including the field whose silent change caused all of this.
  EXPECT_THAT(run.output, testing::HasSubstr("signature=ok"));
  EXPECT_THAT(
      run.output,
      testing::HasSubstr("nodeSize=" + std::to_string(sizeof(CompactOpNode))));

  // One line per operation, each named the way the store names it -- the
  // branch included, whose name is derived from the tree rather than stored.
  EXPECT_THAT(run.output, testing::HasSubstr("op 1  produces=1 "));
  EXPECT_THAT(run.output, testing::HasSubstr("op 4  produces=1a1 "));

  // And what the operation's span actually says, which is the point of
  // rendering an operation rather than hexdumping it: a layout change that
  // shifted a field puts garbage here instead, on the line it happened.
  EXPECT_THAT(run.output, testing::HasSubstr(R"(text="hello")"));
  EXPECT_THAT(run.output, testing::HasSubstr(R"(text=" world")"));
  EXPECT_THAT(run.output, testing::HasSubstr(R"(text=" there")"));
}

TEST_F(XuduDumpTest, aSlicesStructureOperationsSayWhatTheyDid) {
  const auto root = scratch("slice");
  const Sample sample{root / "store", root / "permascroll"};
  zigzag::DimRef dim{zigzag::noCell};
  zigzag::CellRef head{zigzag::noCell};
  {
    Store store(sample.scroll());
    auto at            = store.sliceGenesis(MicroversionId{});
    const auto minted  = store.makeDimension(at, "d.doc");
    at                 = minted.version;
    dim                = minted.dim;
    at                 = store.makeCell(at, "a cell");
    const auto headRef = store.cellRefOf(at);
    ASSERT_TRUE(headRef);
    head = *headRef;
    at   = store.makeCell(at, "another");
    at   = store.setLink(at, head, dim, DimVector::POS, store.cellRefOf(at));
    store.save(sample.store.string());
  }

  const auto run = runDump("--section=ops " + sample.args());
  EXPECT_EQ(run.exitCode, 0) << run.output;

  // The verb decoded beside the raw flags byte, because "flags=0x01" is not
  // what an operation means -- and a cell's content read back through the
  // permascroll, which is the check that nothing shifted underneath it.
  EXPECT_THAT(run.output,
              testing::HasSubstr("[make cell ctx=1] text=\"home\""));
  EXPECT_THAT(run.output,
              testing::HasSubstr("[make cell ctx=1] text=\"d.doc\""));
  EXPECT_THAT(run.output,
              testing::HasSubstr("[make cell ctx=1] text=\"a cell\""));
  // A link says which way, along which dimension, to what -- and whose it is,
  // which is the chain rather than a field.
  EXPECT_THAT(run.output, testing::HasSubstr("[setLink posward dim=" +
                                             std::to_string(dim) + " -> "));
  EXPECT_THAT(run.output,
              testing::HasSubstr(" cell@" + std::to_string(head) + " ctx="));
  EXPECT_THAT(run.output, testing::HasSubstr("kind=structure"));
}

TEST_F(XuduDumpTest, aStoreTheLoaderRefusesIsStillReadable) {
  // The requirement R11 actually imposes. A store from before ops.nodes had a
  // header does not open -- Store::load throws OpsSegmentUnreadable -- and if
  // that were also the end of being able to look at it, the format would have
  // stopped being debuggable rather than stopped being plaintext.
  const auto sample = savedStore(scratch("refused"));
  const auto dir    = sample.store;

  // Put the operations back the way a store written before headers had them:
  // a bare run of nodes, no header.
  {
    std::ifstream in(dir / "ops.nodes", std::ios::binary);
    const std::string held{std::istreambuf_iterator<char>(in),
                           std::istreambuf_iterator<char>()};
    in.close();
    ASSERT_GT(held.size(), xanadu::opsSegmentHeaderBytes);
    std::ofstream out(dir / "ops.nodes", std::ios::binary | std::ios::trunc);
    out.write(held.data() + xanadu::opsSegmentHeaderBytes,
              static_cast<std::streamsize>(held.size() -
                                           xanadu::opsSegmentHeaderBytes));
  }

  // The loader refuses it, which is step 8 working.
  {
    Store reopened;
    EXPECT_THROW(reopened.load(dir.string()), xanadu::OpsSegmentUnreadable);
  }

  // The tool does not.
  const auto run = runDump(sample.args());
  EXPECT_EQ(run.exitCode, 1)
      << "a dump with something wrong in it must say so" << run.output;
  EXPECT_THAT(run.output, testing::HasSubstr("no operations segment signature"))
      << "the dump has to say why, not merely decline";
  EXPECT_THAT(run.output, testing::HasSubstr("header    absent"));

  // The side tables it *can* read are still rendered, which is what makes it
  // worth running on a broken store at all.
  EXPECT_THAT(run.output, testing::HasSubstr("document  "));
}

TEST_F(XuduDumpTest, sectionsAreAddressableSoAFormatChangeCanBeDiffed) {
  // Migration steps 10 and 11 change how a store is written without changing
  // what it says, so --section=ops has to be the part that stays identical
  // across them and --section=header the part where a version bump shows.
  const auto sample = savedStore(scratch("sections"));

  const auto ops = runDump("--section=ops " + sample.args());
  EXPECT_EQ(ops.exitCode, 0) << ops.output;
  EXPECT_THAT(ops.output, testing::HasSubstr("op 1  produces=1 "));
  EXPECT_THAT(ops.output, testing::Not(testing::HasSubstr("header ")));
  EXPECT_THAT(ops.output, testing::Not(testing::HasSubstr("primedia ")));

  const auto header = runDump("--section=header " + sample.args());
  EXPECT_EQ(header.exitCode, 0) << header.output;
  EXPECT_THAT(header.output, testing::HasSubstr("signature=ok"));
  EXPECT_THAT(header.output, testing::Not(testing::HasSubstr("op 1")));

  // Same store, same bytes out: a baseline nothing can diff against is no
  // baseline.
  EXPECT_EQ(runDump("--section=ops " + sample.args()).output, ops.output);

  EXPECT_EQ(runDump("--section=nonsense " + sample.args()).exitCode, 2);
}

TEST_F(XuduDumpTest, keylessDeploymentIsReportedInsteadOfPrintedAsAKey) {
  const auto sample = savedStore(scratch("keyless-deployment"));
  auto tables       = xanadu::readStoreTables(sample.store / "store.tables");
  tables.deployedScrolls.emplace_back();
  const auto deployment = tables.deployedScrolls.size();
  xanadu::writeStoreTables(sample.store / "store.tables", tables);

  const auto run = runDump("--section=scrolls " + sample.args());
  EXPECT_EQ(run.exitCode, 1) << run.output;
  EXPECT_THAT(run.output,
              testing::HasSubstr("deployment " + std::to_string(deployment) +
                                 " has no canonical scroll key"));
  EXPECT_THAT(run.output,
              testing::Not(testing::HasSubstr(
                  "deployment  " + std::to_string(deployment) + " ")));
}

/// The store's operations written out through the compact binary wire format
/// and put back as the only copy, so that reopening the directory has to go
/// through the version 3 decoder.
void roundTripThroughTheWireFormat(const Sample &sample) {
  Store original(sample.scroll());
  original.load(sample.store.string());
  std::vector<xanadu::OpRecord> records;
  for (const auto &id : original.allVersions()) {
    records.push_back(xanadu::OpRecord{id, *original.getOp(id)});
  }
  // Into the operations export, which holds either encoding -- readOpsSpool()
  // tells them apart by magic. Not `ops.spool`: a directory holding one of
  // those is a store from before ops.nodes, and load() refuses it as such.
  std::ofstream out(sample.store / "ops.export",
                    std::ios::binary | std::ios::trunc);
  xanadu::writeBinaryOpsSpool(out, records);
  out.close();
  fs::remove(sample.store / "ops.nodes");
}

TEST_F(XuduDumpTest, theWireFormatRoundTripsWithoutChangingWhatAnythingMeans) {
  // Migration step 10's round trip: write, dump, reload, dump, compare. The
  // compact binary encoding is what travels inside a publication seal, so
  // "the same operations came back" is the property that matters about it,
  // and the dump is how that gets asserted on rather than assumed.
  const auto root = scratch("wire");
  const Sample sample{root / "store", root / "permascroll"};
  {
    Store store(sample.scroll());
    auto at = MicroversionId{};
    at      = store.insert(at, 0, "hello");
    at      = store.insert(at, 5, " world");
    at      = store.erase(at, 0, 1);
    at      = store.insertBreak(at, 3);
    at      = store.rearrange(at, 0, 2, 4);
    store.save(sample.store.string());
  }

  const auto before = runDump("--section=ops " + sample.args());
  ASSERT_EQ(before.exitCode, 0) << before.output;
  ASSERT_THAT(before.output, testing::HasSubstr("kind=pagebreak"));
  ASSERT_THAT(before.output, testing::HasSubstr("kind=rearrange"));

  roundTripThroughTheWireFormat(sample);
  {
    Store reloaded(sample.scroll());
    reloaded.load(sample.store.string());
    reloaded.save(sample.store.string());
  }

  const auto after = runDump("--section=ops " + sample.args());
  EXPECT_EQ(after.exitCode, 0) << after.output;
  EXPECT_EQ(after.output, before.output)
      << "the wire format changed what an operation means";
}

TEST_F(XuduDumpTest, aBranchKeepsItsNameThroughTheWireFormat) {
  // A branch is the case the wire format's branch-ordinal byte exists for,
  // and it is also where a round trip stops being byte-identical: records are
  // emitted in microversion order, so a branch sorts into the middle of the
  // chain it forks from and comes back at a different spool index. That is
  // R4's whole argument for GlobalOpRef, seen from the other side -- the
  // *name* survives and the index does not.
  const auto sample = savedStore(scratch("wirebranch"));

  const auto before = runDump("--section=ops " + sample.args());
  ASSERT_EQ(before.exitCode, 0) << before.output;
  ASSERT_THAT(before.output, testing::HasSubstr("produces=1a1 "));

  roundTripThroughTheWireFormat(sample);
  Store reloaded(sample.scroll());
  reloaded.load(sample.store.string());
  reloaded.save(sample.store.string());

  const auto after = runDump("--section=ops " + sample.args());
  EXPECT_EQ(after.exitCode, 0) << after.output;
  // Every name still there, and still saying the same thing.
  for (const auto *const named :
       {"produces=1 ", "produces=2 ", "produces=3 ", "produces=1a1 "}) {
    EXPECT_THAT(after.output, testing::HasSubstr(named));
  }
  EXPECT_THAT(after.output, testing::HasSubstr(R"(text=" there")"));
  EXPECT_EQ(reloaded.textOf(MicroversionId::parse("1a1")), "hello there");
}

TEST_F(XuduDumpTest, aBareSegmentFileCanBePointedAtDirectly) {
  // The common shape of the problem: one file is suspect and the store around
  // it is beside the point.
  const auto sample = savedStore(scratch("barefile"));
  const auto run    = runDump((sample.store / "ops.nodes").string());
  EXPECT_EQ(run.exitCode, 0) << run.output;
  EXPECT_THAT(run.output, testing::HasSubstr("signature=ok"));
  EXPECT_THAT(run.output, testing::HasSubstr("op 1  produces=1 "));
  // No permascroll named, so nothing to quote from and no text= to render.
  EXPECT_THAT(run.output, testing::Not(testing::HasSubstr("text=")));
}

TEST_F(XuduDumpTest, renameAnnotationsAndStructureKindsAreRendered) {
  const auto root = scratch("renamedump");
  const Sample sample{root / "store", root / "permascroll"};
  {
    Store store(sample.scroll());
    auto at = store.sliceGenesis(MicroversionId{});
    at      = store.renameStructure(at, 1, "renamed_slice");
    store.save(sample.store.string());
  }

  const auto run = runDump("--section=ops " + sample.args());
  EXPECT_EQ(run.exitCode, 0) << run.output;
  EXPECT_THAT(run.output, testing::HasSubstr("[make slice]"));
  EXPECT_THAT(run.output,
              testing::HasSubstr("[make cell ctx=1] text=\"home\""));
  EXPECT_THAT(run.output,
              testing::HasSubstr("rename target=1 name=\"renamed_slice\""));
}

TEST_F(XuduDumpTest, reservedStructureKindReportedAsInvalid) {
  const auto root = scratch("reservedkind");
  const Sample sample{root / "store", root / "permascroll"};
  {
    Store store(sample.scroll());
    static_cast<void>(store.sliceGenesis(MicroversionId{}));
    store.save(sample.store.string());
  }

  // Corrupt op 1's flags to StructureKind::Reserved (verb=0, reserved=0x88)
  {
    const auto nodesPath = sample.store / "ops.nodes";
    std::fstream file(nodesPath,
                      std::ios::in | std::ios::out | std::ios::binary);
    ASSERT_TRUE(file.is_open());
    file.seekg(xanadu::opsSegmentHeaderBytes);
    CompactOpNode node;
    file.read(reinterpret_cast<char *>(&node), sizeof(node));
    node.flags = 0x88; // verb=Make, kind=Reserved
    file.seekp(xanadu::opsSegmentHeaderBytes);
    file.write(reinterpret_cast<const char *>(&node), sizeof(node));
  }

  const auto run = runDump("--section=ops " + sample.args());
  EXPECT_NE(run.exitCode, 0) << run.output;
  EXPECT_THAT(run.output, testing::HasSubstr("invalid (reserved)"));
}

} // namespace
