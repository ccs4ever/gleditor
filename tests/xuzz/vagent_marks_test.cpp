// P39 relocation-mark tests: the `marks` operand on `std:map:set`, the
// post-promotion restate every promote boundary owes a marked Int64
// payload, and the consumers — publish/import/merge and the P16 flag
// window — that keep the manifest honest across folds.
//
// The discipline under test: an Int64 slot is a cell reference only when
// it carries the `d.mesh.relocation -> "cell"` marker, the marker is
// licensed per slot (mapSet's bitmask, refCell, or the emitter's record
// chain), and the referent is ephemeral. Marks on persistent referents
// are refused at mint; stale marks die when the payload stops naming an
// ephemeral cell; and every promote/import/merge boundary harvests the
// marked referents as roots, then restates each payload at its twin.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/p16.hpp"
#include "common/xanadu/vortex/mesh_value.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"
#include "common/xanadu/zigzag/manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace {

using namespace xanadu;
using namespace xanadu::vagent;
using namespace zigzag::vortex;
using namespace zigzag::vortex::mesh;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::Manifold;
using zigzag::noCell;
using zigzag::Posward;

// -- shared helpers ---------------------------------------------------------

/// The `d.mesh.relocation -> "cell"` edge test, kind-agnostic — the same
/// predicate `isCellRelocationHandle` applies before its OpHandle gate.
bool hasRelocationMark(ArenaManifold &arena, VortexCore &core, CellRef cell) {
  const auto dim = findDimensionByName(arena, cellRelocationDimension, &core);
  if (!dim) return false;
  const auto marker = arena.linked(cell, *dim, Posward);
  return marker && arena.textOf(*marker) == cellRelocationMarker;
}

/// Every `(key, value)` payload cell pair of a std:map, walked along the
/// in-order `+d.step` thread the setter maintains.
std::vector<std::pair<CellRef, CellRef>>
mapEntries(ArenaManifold &arena, VortexCore &core, CellRef map) {
  std::vector<std::pair<CellRef, CellRef>> out;
  for (auto key = arena.linked(map, core.dims().step, Posward);
       key && arena.contains(*key);
       key = arena.linked(*key, core.dims().step, Posward)) {
    const auto val = arena.linked(*key, core.dims().values, Posward);
    out.emplace_back(*key, val.value_or(noCell));
  }
  return out;
}

/// A scratch-arena stdlib harness — enough for `std:map` and the
/// relocation dimension without a store behind it.
struct StdHarness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};
};

// -- std:map:set's marks operand ---------------------------------------------

TEST(VagentMarksTest, MapSetMarksOnlyTheLicensedEphemeralPayload) {
  StdHarness h;
  const auto referentK = h.arena.makeCell("key referent");
  const auto referentV = h.arena.makeCell("value referent");
  ASSERT_TRUE(zigzag::isEphemeral(referentK));
  ASSERT_TRUE(zigzag::isEphemeral(referentV));

  const CellRef map = h.stdlib.createMap();
  ASSERT_NE(map, noCell);
  ASSERT_TRUE(h.stdlib.mapSet(map,
                              CellValue(static_cast<std::int64_t>(referentK)),
                              CellValue(static_cast<std::int64_t>(referentV)),
                              mapSetMarkKey | mapSetMarkValue));

  const auto entries = mapEntries(h.arena, h.core, map);
  ASSERT_EQ(entries.size(), 1U);
  const auto [keyCell, valCell] = entries.front();
  EXPECT_TRUE(hasRelocationMark(h.arena, h.core, keyCell))
      << "the licensed key payload names an ephemeral cell";
  EXPECT_TRUE(hasRelocationMark(h.arena, h.core, valCell))
      << "the licensed value payload names an ephemeral cell";
  EXPECT_EQ(relocationTarget(h.arena, keyCell).value_or(noCell), referentK);
  EXPECT_EQ(relocationTarget(h.arena, valCell).value_or(noCell), referentV);
}

TEST(VagentMarksTest, MapSetWithoutLicenseLeavesPayloadsUnmarked) {
  StdHarness h;
  const auto referent = h.arena.makeCell("referent");
  const CellRef map   = h.stdlib.createMap();
  ASSERT_NE(map, noCell);

  // marks = 0: the payloads decode to ephemeral cells but nothing
  // licensed them — integer shape alone never declares a reference.
  ASSERT_TRUE(
      h.stdlib.mapSet(map, CellValue(static_cast<std::int64_t>(referent)),
                      CellValue(static_cast<std::int64_t>(referent)), 0));
  const auto entries = mapEntries(h.arena, h.core, map);
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_FALSE(hasRelocationMark(h.arena, h.core, entries.front().first));
  EXPECT_FALSE(hasRelocationMark(h.arena, h.core, entries.front().second));

  // A one-sided license marks only its own slot.
  ASSERT_TRUE(h.stdlib.mapSet(
      map, CellValue(static_cast<std::int64_t>(referent)),
      CellValue(static_cast<std::int64_t>(referent)), mapSetMarkValue));
  const auto updated = mapEntries(h.arena, h.core, map);
  ASSERT_EQ(updated.size(), 1U);
  EXPECT_FALSE(hasRelocationMark(h.arena, h.core, updated.front().first));
  EXPECT_TRUE(hasRelocationMark(h.arena, h.core, updated.front().second));
}

TEST(VagentMarksTest, MapSetOverwriteClearsTheStaleMark) {
  StdHarness h;
  const auto referent = h.arena.makeCell("referent");
  const CellRef map   = h.stdlib.createMap();
  ASSERT_NE(map, noCell);
  h.stdlib.mapSet(map, "k", CellValue(static_cast<std::int64_t>(referent)),
                  mapSetMarkValue);

  auto entries = mapEntries(h.arena, h.core, map);
  ASSERT_EQ(entries.size(), 1U);
  const CellRef valCell = entries.front().second;
  ASSERT_TRUE(hasRelocationMark(h.arena, h.core, valCell));

  // Restoring a scalar over the same key must drop the mark — the
  // payload no longer names a cell, so the harvest would otherwise read
  // plain integer bits as a position at the next fold.
  h.stdlib.mapSet(map, "k", CellValue(static_cast<std::int64_t>(-7)),
                  mapSetMarkValue);
  entries = mapEntries(h.arena, h.core, map);
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_EQ(entries.front().second, valCell)
      << "the update lands on the same payload cell";
  EXPECT_FALSE(hasRelocationMark(h.arena, h.core, valCell));
  EXPECT_EQ(h.stdlib.mapGet(map, "k"),
            CellValue(static_cast<std::int64_t>(-7)));
}

TEST(VagentMarksTest, MapSetDoesNotMarkPersistentReferents) {
  Store store;
  auto at               = store.sliceGenesis(MicroversionId{});
  at                    = store.makeCell(at, "persistent referent");
  const auto persistent = store.cellRefOf(at);
  ASSERT_TRUE(persistent.has_value());
  ASSERT_FALSE(zigzag::isEphemeral(*persistent));

  const auto base = store.rebuildManifold(at);
  ArenaManifold arena(&base);
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};

  const CellRef map = stdlib.createMap();
  ASSERT_NE(map, noCell);
  stdlib.mapSet(map, "k", CellValue(static_cast<std::int64_t>(*persistent)),
                mapSetMarkValue);
  const auto entries = mapEntries(arena, core, map);
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_FALSE(hasRelocationMark(arena, core, entries.front().second))
      << "a persistent referent names itself across the fold — the mark "
         "would only make exportImageToStore refuse the image";
}

// -- promote + restateMarkedSlots --------------------------------------------

/// Build the canonical marked-slot fixture: an ephemeral referent named
/// only by a marked Int64 payload hanging off `root` — unreachable by
/// the edge walk, reachable only through the harvest.
struct MarkedFixture {
  Store store;
  MicroversionId at;
  ArenaManifold arena;
  VortexCore core{arena};
  CellRef referent{noCell}, slot{noCell}, root{noCell};

  MarkedFixture() {
    at       = store.sliceGenesis(MicroversionId{});
    referent = arena.makeCell("referent");
    slot     = arena.makeScalarCell(static_cast<std::int64_t>(referent));
    markCellRelocation(arena, core, slot);
    const auto linkDim = core.findOrMintDimension("d.p39.link");
    root               = arena.makeCell("root");
    zigzag::expectWritten(arena.link(root, linkDim, Posward, slot));
  }
};

TEST(VagentMarksTest, HarvestedMarkedReferentPromotesAndRestates) {
  MarkedFixture f;
  const auto harvested = harvestRelocationTargets(f.arena);
  ASSERT_EQ(harvested.size(), 1U);
  EXPECT_EQ(harvested.front(), f.referent)
      << "the harvest reaches what the edge walk cannot";

  zigzag::PromotionBudget budget{};
  auto promoted =
      zigzag::promote(f.store, f.at, f.arena, f.root, budget, harvested);
  ASSERT_TRUE(promoted.has_value());

  const auto twinOf = [&](const CellRef ref) -> CellRef {
    const auto it =
        std::find(promoted->arena.begin(), promoted->arena.end(), ref);
    return it == promoted->arena.end()
               ? noCell
               : promoted->cells[static_cast<std::size_t>(
                     it - promoted->arena.begin())];
  };
  const CellRef slotTwin = twinOf(f.slot);
  const CellRef refTwin  = twinOf(f.referent);
  ASSERT_NE(slotTwin, noCell);
  ASSERT_NE(refTwin, noCell);

  // promote() copies Int64 payloads verbatim: before the restate the
  // folded slot still names the dead arena position.
  auto folded = f.store.rebuildManifold(promoted->version);
  ASSERT_TRUE(folded.contains(slotTwin));
  EXPECT_EQ(folded.asInt64(slotTwin).value_or(-1),
            static_cast<std::int64_t>(f.referent));

  const auto restated = xanadu::restateMarkedSlots(f.store, promoted->version,
                                                   f.arena, *promoted);
  EXPECT_NE(restated, promoted->version)
      << "the restate wrote at least the payload op";
  folded = f.store.rebuildManifold(restated);
  EXPECT_EQ(folded.asInt64(slotTwin).value_or(-1),
            static_cast<std::int64_t>(refTwin))
      << "the payload names the referent's persistent twin";
}

TEST(VagentMarksTest, UnharvestedMarkedReferentHasNoTwinToName) {
  MarkedFixture f;
  zigzag::PromotionBudget budget{};
  // No extraRoots: the marked referent is never discovered, so there is
  // nothing for the restate to translate to — the discipline's reason
  // for harvesting before promote, pinned as a negative control.
  auto promoted = zigzag::promote(f.store, f.at, f.arena, f.root, budget, {});
  ASSERT_TRUE(promoted.has_value());
  EXPECT_EQ(
      std::find(promoted->arena.begin(), promoted->arena.end(), f.referent),
      promoted->arena.end());

  const auto restated = xanadu::restateMarkedSlots(f.store, promoted->version,
                                                   f.arena, *promoted);
  EXPECT_EQ(restated, promoted->version)
      << "no twin exists, so no restate op is owed";
}

// -- publish → receive → import → merge ---------------------------------------

class VagentMarksMeshTest : public testing::Test {
protected:
  MutableKeys keys = createMutableKeys();
  NodeId identity{"author", keys.publicKey.hex(), 1};
  std::filesystem::path directory = std::filesystem::temp_directory_path() /
                                    ("xanadu-marks-" + keys.publicKey.hex());
  DirectoryContentSource source;
  SignedProvenance provenance{"fixture authorship", "fixture signature"};

  ~VagentMarksMeshTest() override { std::filesystem::remove_all(directory); }

  void seed(const ValueSeed &value) {
    for (const auto &payload : value.payloads)
      source.add(payload.torrent.file, payload.path.string());
    source.add(value.history.torrentFile,
               (directory / value.history.hash.hex()).string());
    source.add(value.carrier.file, value.carrierPath.string());
  }
};

/// Publish an arena whose root reaches a marked Int64 payload naming an
/// ephemeral referent only the manifest can see.
std::expected<ValueSeed, std::string>
publishMarked(MutableKeys &keys, NodeId &identity, SignedProvenance &provenance,
              const std::filesystem::path &directory, xanadu::Store &output) {
  ArenaManifold arena;
  VortexCore core{arena};
  const auto referent = arena.makeCell("referent");
  const auto slot = arena.makeScalarCell(static_cast<std::int64_t>(referent));
  markCellRelocation(arena, core, slot);
  const auto linkDim = core.findOrMintDimension("d.p39.link");
  const auto root    = arena.makeCell("root");
  zigzag::expectWritten(arena.link(root, linkDim, Posward, slot));
  return publishValue(output, {}, arena, root, keys, identity, provenance,
                      directory);
}

TEST_F(VagentMarksMeshTest, PublishImportMergeCarryTheMarkedReferent) {
  xanadu::Store output;
  auto outgoing = publishMarked(keys, identity, provenance, directory, output);
  ASSERT_TRUE(outgoing) << outgoing.error();
  seed(*outgoing);

  auto received = fetchValue(outgoing->carrier.hash, source,
                             std::make_shared<UserPermascroll>());
  ASSERT_TRUE(received) << received.error();

  xanadu::Store responder;
  responder.setContentSource(&source);
  auto imported = importValue(*received, responder);
  ASSERT_TRUE(imported) << imported.error();

  // The imported arena keeps the marker edge and its payload now names
  // the receiver-local twin — an ephemeral cell of the fresh arena.
  const auto localSlots = markedRelocationSlots(*imported->arena);
  ASSERT_EQ(localSlots.size(), 1U)
      << "the mark edge survived the wire; the payload did not";
  const auto localTarget =
      relocationTarget(*imported->arena, localSlots.front());
  ASSERT_TRUE(localTarget.has_value());
  EXPECT_TRUE(zigzag::isEphemeral(*localTarget));
  EXPECT_TRUE(imported->arena->contains(*localTarget));

  // mergeValues promotes each import into the destination: the marked
  // referent must be harvested as a root and the payload restated at
  // the persistent twin, or the merged fold keeps a dead arena index.
  xanadu::Store merged;
  merged.setContentSource(&source);
  const std::vector<const ReceivedValue *> values{&*received};
  auto results = mergeValues(merged, {}, values);
  ASSERT_TRUE(results) << results.error();
  ASSERT_EQ(results->size(), 1U);
  const auto &promoted = (*results)[0].promoted;

  const auto twinOf = [&](const CellRef ref) -> CellRef {
    const auto it =
        std::find(promoted.arena.begin(), promoted.arena.end(), ref);
    return it == promoted.arena.end() ? noCell
                                      : promoted.cells[static_cast<std::size_t>(
                                            it - promoted.arena.begin())];
  };
  const CellRef persistentSlot = twinOf(localSlots.front());
  const CellRef persistentRef  = twinOf(*localTarget);
  ASSERT_NE(persistentSlot, noCell);
  ASSERT_NE(persistentRef, noCell);

  const auto folded = merged.rebuildManifold(promoted.version);
  ASSERT_TRUE(folded.contains(persistentSlot));
  EXPECT_EQ(folded.asInt64(persistentSlot).value_or(-1),
            static_cast<std::int64_t>(persistentRef))
      << "the merged payload names the referent's persistent twin";
}

// -- FieldSet's marks operand -------------------------------------------------
//
// `#SET` (owner-relative `field := v`) writes a runtime-resolved member's
// payload — the one write path where the slot is not known at emission.
// Its optional fourth input carries the same license discipline as
// `std:map:set`'s marks operand: bit0 says the written value may be a
// cell index; the op gates the mint on isEphemeral and clears a stale
// mark when the payload stops naming one.

/// A one-field Vlog record `S(field: _)`, the term shape FieldSet resolves
/// (a member chained straight on +d.step is no field of anything since
/// V1c). @p member is set to the cell the field's position stands for,
/// the one FieldSet writes.
CellRef fieldTerm(VortexCore &core, const std::string_view field,
                  CellRef &member) {
  auto vlog       = core.vlog();
  const auto term = vlog.makeRecord(
      "S", {{core.arena().makeScalarCell(std::int64_t{0}), field}});
  EXPECT_TRUE(term.has_value());
  const auto position = vlog.fieldOf(*term, field);
  EXPECT_TRUE(position.has_value());
  member = vlog.deref(*position);
  return *term;
}

/// The term fixture FieldSet resolves. Each runSet mints a fresh op bound
/// to the same term — #SET's operands are value cells (a reference to the
/// subject, the name the field text, the value the payload, the last input
/// the raw marks bitmask).
struct FieldSetFixture {
  StdHarness h;
  CellRef subject{noCell}, member{noCell}, wrote{noCell}, nameIn{noCell};

  void build(std::string_view field) {
    subject = fieldTerm(h.core, field, member);
    nameIn  = h.arena.makeCell(field);
    wrote   = h.arena.makeCell();
  }

  bool runSet(CellRef valueIn, std::int64_t marks) {
    const auto set = h.vm.mintOpcode(OpcodeKind::FieldSet, "#SET");
    h.core.bindInput(set, h.arena.makeReference(subject).value());
    h.core.bindInput(set, nameIn);
    h.core.bindInput(set, valueIn);
    h.core.bindInput(set, h.arena.makeScalarCell(marks));
    h.core.bindOutput(set, wrote);
    return h.vm.step(h.vm.spawnCursor(set)).success;
  }
};

TEST(VagentMarksTest, FieldSetMarksLicensedCellPayload) {
  FieldSetFixture f;
  const auto referent = f.h.arena.makeCell("referent");
  ASSERT_TRUE(zigzag::isEphemeral(referent));
  f.build("f");
  ASSERT_TRUE(
      f.runSet(f.h.arena.makeScalarCell(static_cast<std::int64_t>(referent)),
               fieldSetMarkValue));
  EXPECT_EQ(f.h.core.render(f.wrote), CellValue(true));
  EXPECT_EQ(f.h.arena.asInt64(f.member).value_or(-1),
            static_cast<std::int64_t>(referent));
  EXPECT_TRUE(hasRelocationMark(f.h.arena, f.h.core, f.member))
      << "the licensed cell-index payload names an ephemeral referent";
  EXPECT_EQ(relocationTarget(f.h.arena, f.member).value_or(noCell), referent);
}

TEST(VagentMarksTest, FieldSetLicenseAndClearDiscipline) {
  FieldSetFixture f;
  const auto referent = f.h.arena.makeCell("referent");
  f.build("f");

  // marks=0: the payload decodes to an ephemeral cell but nothing
  // licensed it — integer shape alone never declares a reference.
  ASSERT_TRUE(f.runSet(
      f.h.arena.makeScalarCell(static_cast<std::int64_t>(referent)), 0));
  EXPECT_FALSE(hasRelocationMark(f.h.arena, f.h.core, f.member));

  // Licensed cell payload marks; a licensed scalar rewrite clears —
  // the harvest would otherwise read the plain -7 as a position.
  ASSERT_TRUE(
      f.runSet(f.h.arena.makeScalarCell(static_cast<std::int64_t>(referent)),
               fieldSetMarkValue));
  ASSERT_TRUE(hasRelocationMark(f.h.arena, f.h.core, f.member));
  ASSERT_TRUE(
      f.runSet(f.h.arena.makeScalarCell(std::int64_t{-7}), fieldSetMarkValue));
  EXPECT_EQ(f.h.arena.asInt64(f.member).value_or(-1), -7);
  EXPECT_FALSE(hasRelocationMark(f.h.arena, f.h.core, f.member))
      << "a licensed scalar payload drops the stale mark";
}

TEST(VagentMarksTest, FieldSetMarkedPayloadPromotesAndRestates) {
  Store store;
  const auto at = store.sliceGenesis(MicroversionId{});
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  const auto referent = arena.makeCell("referent");
  CellRef member{noCell};
  const auto subject = fieldTerm(core, "f", member);

  const auto set = vm.mintOpcode(OpcodeKind::FieldSet, "#SET");
  core.bindInput(set, arena.makeReference(subject).value());
  core.bindInput(set, arena.makeCell("f"));
  core.bindInput(set,
                 arena.makeScalarCell(static_cast<std::int64_t>(referent)));
  core.bindInput(set, arena.makeScalarCell(fieldSetMarkValue));
  core.bindOutput(set, arena.makeCell());
  ASSERT_TRUE(vm.step(vm.spawnCursor(set)).success);
  ASSERT_TRUE(hasRelocationMark(arena, core, member));

  // The harvest reaches the referent through the member's mark — the
  // int64 payload is invisible to the edge walk, exactly like a map
  // value slot.
  const auto harvested = harvestRelocationTargetsFor(arena, subject);
  ASSERT_EQ(harvested.size(), 1U);
  EXPECT_EQ(harvested.front(), referent);

  zigzag::PromotionBudget budget{};
  auto promoted = zigzag::promote(store, at, arena, subject, budget, harvested);
  ASSERT_TRUE(promoted.has_value());
  const auto twinOf = [&](const CellRef ref) -> CellRef {
    const auto it =
        std::find(promoted->arena.begin(), promoted->arena.end(), ref);
    return it == promoted->arena.end()
               ? noCell
               : promoted->cells[static_cast<std::size_t>(
                     it - promoted->arena.begin())];
  };
  const CellRef memberTwin = twinOf(member);
  const CellRef refTwin    = twinOf(referent);
  ASSERT_NE(memberTwin, noCell);
  ASSERT_NE(refTwin, noCell);

  auto folded = store.rebuildManifold(promoted->version);
  ASSERT_TRUE(folded.contains(memberTwin));
  EXPECT_EQ(folded.asInt64(memberTwin).value_or(-1),
            static_cast<std::int64_t>(referent))
      << "promote copies Int64 payloads verbatim — pre-restate it names "
         "the dead arena position";

  const auto restated =
      xanadu::restateMarkedSlots(store, promoted->version, arena, *promoted);
  folded = store.rebuildManifold(restated);
  EXPECT_EQ(folded.asInt64(memberTwin).value_or(-1),
            static_cast<std::int64_t>(refTwin))
      << "the field payload names the referent's persistent twin";
}

TEST(VagentMarksTest, MapSetMarkedPayloadPromotesAndRestates) {
  Store store;
  const auto at = store.sliceGenesis(MicroversionId{});
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};

  // The real #MAP_SET channel — not a hand-marked fixture: the value
  // bit licenses the mark, the op mints it on the ephemeral referent.
  const auto referent = arena.makeCell("referent");
  const auto map      = stdlib.createMap();
  ASSERT_NE(map, noCell);
  stdlib.mapSet(map, "k", CellValue(static_cast<std::int64_t>(referent)),
                mapSetMarkValue);

  const auto entries = mapEntries(arena, core, map);
  ASSERT_EQ(entries.size(), 1U);
  const auto valueCell = entries.front().second;
  ASSERT_TRUE(hasRelocationMark(arena, core, valueCell));

  // The referent hangs off the value payload only — invisible to the
  // edge walk, reachable only through the harvest's marked-slot scan.
  const auto harvested = harvestRelocationTargets(arena);
  EXPECT_NE(std::ranges::find(harvested, referent), harvested.end())
      << "the marked value slot's referent is a promotion root";

  zigzag::PromotionBudget budget{};
  auto promoted = zigzag::promote(store, at, arena, map, budget, harvested);
  ASSERT_TRUE(promoted.has_value());
  const auto twinOf = [&](const CellRef ref) -> CellRef {
    const auto it =
        std::find(promoted->arena.begin(), promoted->arena.end(), ref);
    return it == promoted->arena.end()
               ? noCell
               : promoted->cells[static_cast<std::size_t>(
                     it - promoted->arena.begin())];
  };
  const CellRef valueTwin = twinOf(valueCell);
  const CellRef refTwin   = twinOf(referent);
  ASSERT_NE(valueTwin, noCell);
  ASSERT_NE(refTwin, noCell);

  auto folded = store.rebuildManifold(promoted->version);
  ASSERT_TRUE(folded.contains(valueTwin));
  EXPECT_EQ(folded.asInt64(valueTwin).value_or(-1),
            static_cast<std::int64_t>(referent))
      << "promote copies Int64 payloads verbatim — pre-restate it names "
         "the dead arena position";

  const auto restated =
      xanadu::restateMarkedSlots(store, promoted->version, arena, *promoted);
  folded = store.rebuildManifold(restated);
  EXPECT_EQ(folded.asInt64(valueTwin).value_or(-1),
            static_cast<std::int64_t>(refTwin))
      << "the map value payload names the referent's persistent twin";
}

// -- the P16 flag window
// -------------------------------------------------------

TEST(VagentMarksTest, P16WindowLeavesRecordlessMarkedSlotsAlone) {
  ArenaManifold arena;
  VortexCore core{arena};
  const auto agent   = arena.makeCell("agent");
  const auto program = arena.makeCell("program");
  auto binds         = mintMetaBindSet(arena, core, program, agent);
  ASSERT_TRUE(binds.has_value()) << (binds ? "" : binds.error());

  // A marked Int64 slot with no +d.refs record anywhere, attached to the
  // agent's own state subgraph — the P39 payload shape the subgraph-scoped
  // marker scan exists to reach.
  const auto referent = arena.makeCell("referent");
  const auto slot = arena.makeScalarCell(static_cast<std::int64_t>(referent));
  zigzag::expectWritten(arena.link(
      slot, core.findOrMintDimension(xanadu::cellRelocationDimension), Posward,
      arena.makeCell("cell")));
  const auto slotVar = arena.makeCell("p39-slot");
  zigzag::expectWritten(arena.link(slotVar, core.dims().values, Posward, slot));
  zigzag::expectWritten(arena.link(agent, core.dims().vars, Posward, slotVar));

  // A native OpHandle binding carrying the same marker inside the agent's
  // subgraph — the shape bindInput/bindOutput mint by the thousand. The
  // scoped scan sees it; it was never Int64 and must keep its kind through
  // the whole window.
  const auto operand = arena.makeCell("operand");
  const auto binding = arena.makeCell();
  zigzag::expectWritten(arena.setValueBits(
      binding, ValueKind::OpHandle, static_cast<std::uint64_t>(operand)));
  zigzag::expectWritten(arena.link(
      binding, core.findOrMintDimension(xanadu::cellRelocationDimension),
      Posward, arena.makeCell("cell")));
  const auto bindingVar = arena.makeCell("p39-binding");
  zigzag::expectWritten(
      arena.link(bindingVar, core.dims().values, Posward, binding));
  zigzag::expectWritten(
      arena.link(slotVar, core.dims().vars, Posward, bindingVar));

  const auto slots = markedRelocationSlots(arena);
  EXPECT_NE(std::find(slots.begin(), slots.end(), slot), slots.end());
  EXPECT_NE(std::find(slots.begin(), slots.end(), binding), slots.end());

  int publishes = 0;
  auto ceremony =
      makeP16Ceremony([&](void) -> std::expected<void, std::string> {
        ++publishes;
        return {};
      });
  ASSERT_TRUE(ceremony->onFlagged());
  // The window re-kinds nothing: promote reaches the marked slot's
  // referent through its relocation mark, so the payload keeps its
  // Int64 spelling and every op may still read it.
  EXPECT_EQ(arena.valueKindOf(slot), ValueKind::Int64)
      << "the recordless marked slot keeps its kind through the window";
  EXPECT_EQ(arena.asInt64(slot).value_or(-1),
            static_cast<std::int64_t>(referent));
  EXPECT_EQ(arena.valueKindOf(binding), ValueKind::OpHandle);

  ASSERT_TRUE(ceremony->onFlaggedTurnEnd().has_value());
  EXPECT_EQ(publishes, 1);
  EXPECT_EQ(arena.valueKindOf(slot), ValueKind::Int64);
  EXPECT_EQ(arena.asInt64(slot).value_or(-1),
            static_cast<std::int64_t>(referent))
      << "the original arena position is still the payload";
  EXPECT_EQ(arena.valueKindOf(binding), ValueKind::OpHandle)
      << "a native OpHandle binding was never Int64";
  EXPECT_EQ(relocationTarget(arena, slot).value_or(noCell), referent)
      << "the mark is what carries the slot across a publish";
}

} // namespace
