#include "common/xanadu/vagent/runtime/epistemic_translate_registry.hpp"

#include <algorithm>
#include <array>

#include "common/xanadu/vagent/runtime/epistemic_abi_calibration.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_clock.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_groups.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_liveness.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_shape.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vagent::runtime {

namespace {

using zigzag::CellRef;
using zigzag::DimVector;

// -- Samples ---------------------------------------------------------------

void put(const PopulateContext &c, std::string_view name,
         const WireValue &value) {
  setField(c.arena, c.vd, c.profile, name, writeValue(c.arena, c.vd, value));
}

void appendToList(const PopulateContext &c, std::string_view name,
                  const WireValue &element) {
  const auto list = fieldValue(c.arena, c.vd, c.profile, name);
  if (!list) {
    put(c, name, WireValue::list({element}));
    return;
  }
  const auto made = writeValue(c.arena, c.vd, element);
  if (const auto first = c.arena.linked(*list, c.vd.grab)) {
    zigzag::expectWritten(
        c.arena.link(zigzag::rankTail(c.arena, *first, c.vd.step), c.vd.step,
                     DimVector::POS, made));
  } else {
    zigzag::expectWritten(c.arena.link(*list, c.vd.grab, DimVector::POS, made));
  }
}

WireRecord sampleObservation(const std::string &token, std::string_view status,
                             std::optional<std::string_view> retiredBy,
                             std::int64_t sequence, bool optionalFields) {
  const auto text = [](std::string_view v) {
    return WireValue::text(std::string(v));
  };
  WireRecord r;
  r.set(std::string(kObsStatus), text(status));
  r.set(std::string(kObsVerdict), text(kObsVerdictUntested));
  r.set(std::string(kObsVerdictEpoch), WireValue::integer(0));
  r.set(std::string(kObsVerdictRevisions), WireValue::list({}));
  r.set(std::string(kObsPinned), WireValue::boolean(false));
  r.set(std::string(kObsProfile), WireValue::text(token));
  r.set(std::string(kObsHealth), text(kObsHealthDegraded));
  r.set(std::string(kObsHealthFraction), WireValue::real(0.25));
  r.set(std::string(kObsPredicate), text("sample"));
  r.set(std::string(kObsSource), WireValue::text(token));
  WireRecord tuple;
  tuple.set("0", text("key"));
  tuple.set("1", WireValue::real(1.5));
  r.set(std::string(kObsTuple), WireValue::record(std::move(tuple)));
  r.set(std::string(kObsIncarnation), WireValue::integer(1));
  r.set(std::string(kObsEventId),
        WireValue::text("sample-" + std::to_string(sequence)));
  r.set(std::string(kObsDigest), text("d1"));
  r.set(std::string(kObsSequence), WireValue::integer(sequence));
  r.set(std::string(kObsAcquiredAt), WireValue::real(10.0 + sequence));
  r.set(std::string(kObsAcquiredUncertainty), WireValue::real(0.5));
  r.set(std::string(kObsClockBasis), text("wall"));
  r.set(std::string(kObsClockEpoch), WireValue::integer(1));
  r.set(std::string(kObsClockMappingVersion), WireValue::integer(1));
  r.set(std::string(kObsFrame), text("enu"));
  r.set(std::string(kObsUnits), text("m"));
  r.set(std::string(kObsReceivedSteady), WireValue::real(11.0));
  r.set(std::string(kObsReceivedWall), WireValue::real(12.0));
  if (optionalFields) {
    r.set(std::string(kObsVariance), WireValue::real(0.125));
    r.set(std::string(kObsRelayedBy), text("relay"));
    r.set(std::string(kObsVersion), WireValue::integer(kObservationVersion));
    r.set(std::string(kObsDomain), text("sample-domain"));
    r.set(std::string(kObsModel), text("beta_reputation"));
    r.set(std::string(kObsModelEpoch), WireValue::integer(0));
    r.set(std::string(kObsCalibrationEpoch), WireValue::integer(0));
    r.set(std::string(kObsFeatureSchema), WireValue::integer(0));
    r.set(std::string(kObsFeatures), WireValue::list({}));
    r.set(std::string(kObsCountedCodesVersion),
          WireValue::integer(kHealthRefusalCodesVersion));
    r.set(std::string(kObsClockInstance), text("instance"));
    r.set(std::string(kObsAcquiredDevice),
          WireValue::integer(1'700'000'000'000'000'000));
    r.set(std::string(kObsSentDevice),
          WireValue::integer(1'700'000'000'500'000'000));
    r.set(std::string(kObsDeviceUncertainty), WireValue::integer(2'000'000));
  }
  if (retiredBy) r.set(std::string(kObsRetiredBy), text(*retiredBy));
  return r;
}

/// A record and its clone occurrence: the value cell of the `profile` field
/// is spliced in after the profile's master, as ingestion does.
void addRecord(const PopulateContext &c, CellRef anchor,
               std::optional<zigzag::DimRef> rankDim, std::string_view status,
               std::optional<std::string_view> retiredBy, std::int64_t seq,
               bool optionalFields) {
  const auto token = c.arena.textOf(c.profile);
  const auto record =
      writeValue(c.arena, c.vd,
                 WireValue::record(sampleObservation(token, status, retiredBy,
                                                     seq, optionalFields)));
  const auto view = fieldValue(c.arena, c.vd, record, kObsProfile);
  if (!view) return;
  const auto old = c.arena.linked(c.profile, c.clone);
  zigzag::expectWritten(
      c.arena.link(c.profile, c.clone, DimVector::POS, *view));
  if (old)
    zigzag::expectWritten(c.arena.link(*view, c.clone, DimVector::POS, old));
  appendToRank(c.arena, anchor, rankDim.value_or(c.epistemic), record);
}

// -- I3-1: profiles, histories and the policy master -----------------------

void populateNothing(const PopulateContext &) {}

void populateScalars(const PopulateContext &c) {
  put(c, kProfileRejectionStreak, WireValue::integer(3));
  put(c, kProfileRejectCount, WireValue::integer(7));
  put(c, kProfileContentRefusals, WireValue::integer(2));
  put(c, kProfileRefusedCount, WireValue::integer(5));
  put(c, kProfileLastRefusal, WireValue::text("StaleSequence"));
  put(c, kProfileFaulted, WireValue::boolean(true));
}

void populateLiveness(const PopulateContext &c) {
  put(c, kProfileLastReceive, WireValue::real(123.5));
  put(c, kProfileLastContact, WireValue::real(124.5));
  put(c, kProfileLivenessInstance, WireValue::text("fedcba9876543210"));
}

void populateSilence(const PopulateContext &c) {
  put(c, kProfileSilent, WireValue::boolean(true));
  put(c, kProfileSilentSince, WireValue::real(125.25));
  put(c, kProfileSilentCause,
      WireValue::text(std::string(kSilentCauseHeartbeat)));
}

void populateStreams(const PopulateContext &c) {
  auto streams = fieldValue(c.arena, c.vd, c.profile, kProfileStreams);
  if (!streams) {
    put(c, kProfileStreams, WireValue::record({}));
    streams = fieldValue(c.arena, c.vd, c.profile, kProfileStreams);
  }
  if (streams)
    setField(c.arena, c.vd, *streams, "sample_stream",
             c.arena.makeScalarCell(std::int64_t{9}));
}

void populateDedup(const PopulateContext &c) {
  WireRecord seen;
  seen.type = "Seen";
  seen.set(std::string(kObsIncarnation), WireValue::integer(1));
  seen.set(std::string(kObsEventId), WireValue::text("sample-dedup"));
  seen.set(std::string(kObsDigest), WireValue::text("d2"));
  appendToList(c, kProfileDedup, WireValue::record(std::move(seen)));
}

void populateViews(const PopulateContext &c) {
  if (c.support)
    addRecord(c, *c.support, std::nullopt, kObsStatusCurrent, std::nullopt, 101,
              false);
}

void populateHealthScalars(const PopulateContext &c) {
  put(c, kProfileResetEpoch, WireValue::integer(2));
  put(c, kProfileActionSeq, WireValue::integer(3));
  put(c, kProfileFaultSeq, WireValue::integer(1));
  // What the estimator writes for the one reason and one action the samples
  // below add; the plan refuses any other figure.
  put(c, kProfileHealthCells, WireValue::integer(healthCellsOf(1, 1)));
  put(c, kProfileHealthRefusedWeight, WireValue::real(0.75));
  put(c, kProfileHealthWeight, WireValue::real(1.5));
}

void populateReportFloor(const PopulateContext &c) {
  put(c, kProfileReportFloor, WireValue::integer(42));
}

void populateReasons(const PopulateContext &c) {
  WireRecord reason;
  reason.set(std::string(kReasonKind),
             WireValue::text(std::string(kReasonKindDegraded)));
  reason.set(std::string(kReasonCode),
             WireValue::text(std::string(kHealthCodeFraction)));
  reason.set(std::string(kReasonOrigin),
             WireValue::text(std::string(kReasonOriginOperator)));
  reason.set(std::string(kReasonGrant), WireValue::text("grant-1"));
  reason.set(std::string(kReasonIssuer), WireValue::text(std::string(64, 'c')));
  reason.set(std::string(kReasonIncarnation), WireValue::integer(1));
  reason.set(std::string(kReasonWall), WireValue::real(99.5));
  appendToList(c, kProfileReasons, WireValue::record(std::move(reason)));
}

void populateActions(const PopulateContext &c) {
  WireRecord action;
  action.set(std::string(kActionSeq), WireValue::integer(4));
  action.set(std::string(kReasonKind),
             WireValue::text(std::string(kHealthKindClear)));
  action.set(std::string(kReasonCode),
             WireValue::text(std::string(kHealthCodeFraction)));
  action.set(std::string(kActionCount), WireValue::integer(1));
  action.set(std::string(kActionRemoved), WireValue::integer(1));
  appendToList(c, kProfileActions, WireValue::record(std::move(action)));
}

void populateHistory(const PopulateContext &c) {
  if (c.support)
    addRecord(c, *c.support, std::nullopt, kObsStatusRetired, kRetiredByAdvance,
              102, false);
}

void populateRecordFields(const PopulateContext &c) {
  if (c.support)
    addRecord(c, *c.support, std::nullopt, kObsStatusCurrent, std::nullopt, 103,
              true);
}

void populateSignedTime(const PopulateContext &c) {
  if (c.support)
    addRecord(c, *c.support, std::nullopt, kObsStatusCurrent, std::nullopt, 105,
              true);
}

void populateStreamClock(const PopulateContext &c) {
  auto streams = fieldValue(c.arena, c.vd, c.profile, kProfileStreams);
  if (!streams) {
    put(c, kProfileStreams, WireValue::record({}));
    streams = fieldValue(c.arena, c.vd, c.profile, kProfileStreams);
  }
  if (!streams) return;
  WireRecord stream;
  stream.set(std::string(kObsSequence), WireValue::integer(4));
  stream.set(std::string(kObsClockEpoch), WireValue::integer(2));
  stream.set(std::string(kObsClockMappingVersion), WireValue::integer(3));
  stream.set(std::string(kStreamClockInstance),
             WireValue::text("0123456789abcdef"));
  setField(c.arena, c.vd, *streams, "clocked_stream",
           writeValue(c.arena, c.vd, WireValue::record(std::move(stream))));
}

void populateStreamLiveness(const PopulateContext &c) {
  auto streams = fieldValue(c.arena, c.vd, c.profile, kProfileStreams);
  if (!streams) {
    put(c, kProfileStreams, WireValue::record({}));
    streams = fieldValue(c.arena, c.vd, c.profile, kProfileStreams);
  }
  if (!streams) return;
  WireRecord stream;
  stream.set(std::string(kObsSequence), WireValue::integer(5));
  stream.set(std::string(kObsClockEpoch), WireValue::integer(1));
  stream.set(std::string(kObsClockMappingVersion), WireValue::integer(1));
  stream.set(std::string(kStreamReceived), WireValue::real(126.125));
  stream.set(std::string(kStreamStale), WireValue::boolean(true));
  setField(c.arena, c.vd, *streams, "live_stream",
           writeValue(c.arena, c.vd, WireValue::record(std::move(stream))));
}

void populateStreamFreeze(const PopulateContext &c) {
  auto streams = fieldValue(c.arena, c.vd, c.profile, kProfileStreams);
  if (!streams) {
    put(c, kProfileStreams, WireValue::record({}));
    streams = fieldValue(c.arena, c.vd, c.profile, kProfileStreams);
  }
  if (!streams) return;
  WireRecord stream;
  stream.set(std::string(kObsSequence), WireValue::integer(6));
  stream.set(std::string(kObsClockEpoch), WireValue::integer(1));
  stream.set(std::string(kObsClockMappingVersion), WireValue::integer(1));
  stream.set(std::string(kStreamFrozen), WireValue::boolean(true));
  stream.set(std::string(kStreamFrozenUntil), WireValue::real(130.5));
  setField(c.arena, c.vd, *streams, "frozen_stream",
           writeValue(c.arena, c.vd, WireValue::record(std::move(stream))));
}

void populateCalibration(const PopulateContext &c) {
  for (const auto cell : zigzag::rankAfter(c.arena, c.profile, c.epistemic)) {
    if (c.arena.textOf(cell) != kCalibRecordName) continue;
    setField(c.arena, c.vd, cell, kCalibAlpha, c.arena.makeScalarCell(3.5));
    setField(c.arena, c.vd, cell, kCalibBeta, c.arena.makeScalarCell(2.25));
    setField(c.arena, c.vd, cell, kCalibGateRejected,
             c.arena.makeScalarCell(1.5));
    setField(c.arena, c.vd, cell, kCalibGateEvents,
             c.arena.makeScalarCell(4.0));
    setField(c.arena, c.vd, cell, kCalibLedgerCells,
             c.arena.makeScalarCell(std::int64_t{0}));
    return;
  }
}

void populateProfileGateCounters(const PopulateContext &c) {
  put(c, kProfileGateRejectedFast, WireValue::real(1.25));
  put(c, kProfileGateEventsFast, WireValue::real(8.0));
  put(c, kProfileGateRejectedSlow, WireValue::real(2.5));
  put(c, kProfileGateEventsSlow, WireValue::real(16.0));
}

void populateFrozenStamp(const PopulateContext &c) {
  if (!c.support) return;
  for (const auto rec : zigzag::rankAfter(c.arena, *c.support, c.epistemic)) {
    setField(c.arena, c.vd, rec, kObsFrozen, c.arena.makeScalarCell(true));
    return;
  }
}

void populateRetiredChain(const PopulateContext &c) {
  const auto trust = registerDimensions(c.arena).trust;
  for (const auto cell : zigzag::rankAfter(c.arena, c.profile, c.epistemic)) {
    if (c.arena.textOf(cell) == kCalibRecordName) {
      addRecord(c, cell, trust, kObsStatusRetired, kRetiredByRetire, 104, true);
      return;
    }
  }
}

CellRef agentOfProfile(const PopulateContext &c) {
  const auto trust = registerDimensions(c.arena).trust;
  CellRef cur      = c.profile;
  while (const auto prev = c.arena.linked(cur, trust, DimVector::NEG))
    cur = *prev;
  return cur;
}

void populateLabelLedger(const PopulateContext &c) {
  for (const auto calib : zigzag::rankAfter(c.arena, c.profile, c.epistemic)) {
    if (c.arena.textOf(calib) != kCalibRecordName) continue;
    const auto calEp = fieldValue(c.arena, c.vd, calib, kCalibCalibrationEpoch);
    const auto modEp = fieldValue(c.arena, c.vd, calib, kCalibModelEpoch);
    const auto featSch = fieldValue(c.arena, c.vd, calib, kCalibFeatureSchema);
    const auto ledger  = fieldValue(c.arena, c.vd, calib, kCalibLedger);
    if (!calEp || !modEp || !featSch || !ledger) return;

    const auto entry = c.arena.makeCell(kLedgerEntryRecordName);
    setField(c.arena, c.vd, entry, kLedgerTargetObsId,
             c.arena.makeCell(std::string_view("sample-obs-1")));
    setField(c.arena, c.vd, entry, kLedgerTargetVersion,
             c.arena.makeScalarCell(std::int64_t{kObservationVersion}));
    setField(c.arena, c.vd, entry, kLedgerCalibrationEpoch,
             c.arena.makeScalarCell(c.arena.asInt64(*calEp).value_or(0)));
    setField(c.arena, c.vd, entry, kLedgerModelEpoch,
             c.arena.makeScalarCell(c.arena.asInt64(*modEp).value_or(0)));
    setField(c.arena, c.vd, entry, kLedgerFeatureSchema,
             c.arena.makeScalarCell(c.arena.asInt64(*featSch).value_or(0)));
    setField(c.arena, c.vd, entry, kLedgerEffectiveId,
             c.arena.makeCell(std::string_view("sample-eff-1")));
    setField(c.arena, c.vd, entry, kLedgerY,
             c.arena.makeScalarCell(std::int64_t{1}));
    setField(c.arena, c.vd, entry, kLedgerQ, c.arena.makeScalarCell(0.75));
    setField(c.arena, c.vd, entry, kLedgerOrdinal,
             c.arena.makeScalarCell(std::int64_t{0}));
    setField(c.arena, c.vd, entry, kLedgerEvidenceRef,
             c.arena.makeCell(std::string_view("ev-sample-1")));
    setField(c.arena, c.vd, entry, kLedgerPredecessor,
             c.arena.makeCell(std::string_view("sample-eff-0")));
    const auto featList = writeValue(
        c.arena, c.vd,
        WireValue::list({WireValue::real(0.1), WireValue::real(0.2),
                         WireValue::real(0.3), WireValue::real(0.4)}));
    setField(c.arena, c.vd, entry, kLedgerFeatures, featList);

    if (const auto first = c.arena.linked(*ledger, c.vd.grab)) {
      zigzag::expectWritten(
          c.arena.link(zigzag::rankTail(c.arena, *first, c.vd.step), c.vd.step,
                       DimVector::POS, entry));
    } else {
      zigzag::expectWritten(
          c.arena.link(*ledger, c.vd.grab, DimVector::POS, entry));
    }
    setField(c.arena, c.vd, calib, kCalibLabelCount,
             c.arena.makeScalarCell(std::int64_t{1}));
    setField(c.arena, c.vd, calib, kCalibNextOrdinal,
             c.arena.makeScalarCell(std::int64_t{1}));
    setField(c.arena, c.vd, calib, kCalibLedgerCells,
             c.arena.makeScalarCell(std::int64_t{kLedgerMaxCellsPerEntry}));
    setField(c.arena, c.vd, calib, kCalibAlpha, c.arena.makeScalarCell(4.25));

    const auto agent = agentOfProfile(c);
    CellRef counter  = zigzag::noCell;
    for (const auto rec : zigzag::rankAfter(c.arena, agent, c.epistemic)) {
      if (c.arena.textOf(rec) == kLedgerCounterRecordName) {
        counter = rec;
        break;
      }
    }
    if (counter == zigzag::noCell) {
      counter = c.arena.makeCell(kLedgerCounterRecordName);
      setField(c.arena, c.vd, counter, kLedgerCounterField,
               c.arena.makeScalarCell(std::int64_t{1}));
      zigzag::expectWritten(
          c.arena.link(zigzag::rankTail(c.arena, agent, c.epistemic),
                       c.epistemic, DimVector::POS, counter));
    } else {
      const auto cur = fieldValue(c.arena, c.vd, counter, kLedgerCounterField);
      const auto val = cur ? c.arena.asInt64(*cur).value_or(0) : 0;
      setField(c.arena, c.vd, counter, kLedgerCounterField,
               c.arena.makeScalarCell(val + 1));
    }
    return;
  }
}

void populateVerificationVersions(const PopulateContext &c) {
  const auto agent = agentOfProfile(c);
  const auto vv    = c.arena.makeCell(kVerVerRecordName);
  setField(c.arena, c.vd, vv, kVerVerEvidenceRef,
           c.arena.makeCell(std::string_view("ev-sample-1")));
  setField(c.arena, c.vd, vv, kVerVerIssuer,
           c.arena.makeCell(std::string_view(std::string(64, 'e'))));
  setField(c.arena, c.vd, vv, kVerVerIncarnation,
           c.arena.makeScalarCell(std::int64_t{1}));
  setField(c.arena, c.vd, vv, kVerVerSequence,
           c.arena.makeScalarCell(std::int64_t{1}));
  setField(c.arena, c.vd, vv, kVerVerAction,
           c.arena.makeCell(std::string_view("confirm")));
  setField(c.arena, c.vd, vv, kVerVerWall, c.arena.makeScalarCell(100.5));
  setField(c.arena, c.vd, vv, kVerVerGrantId,
           c.arena.makeCell(std::string_view("grant-sample-1")));
  zigzag::expectWritten(
      c.arena.link(zigzag::rankTail(c.arena, agent, c.epistemic), c.epistemic,
                   DimVector::POS, vv));
}

void populateDependenceGroups(const PopulateContext &c) {
  const auto agent  = agentOfProfile(c);
  const auto belief = registerDimensions(c.arena).belief;
  const auto token  = c.arena.textOf(c.profile);
  for (const auto pred : zigzag::rankAfter(c.arena, agent, belief)) {
    const auto master = c.arena.linked(pred, c.epistemic);
    if (!master) continue;
    const auto predName = c.arena.textOf(pred);
    setField(c.arena, c.vd, *master, kPolicyGroupEpoch,
             c.arena.makeScalarCell(std::int64_t{1}));
    auto groups = fieldValue(c.arena, c.vd, *master, kPolicyGroups);
    if (!groups) {
      setField(c.arena, c.vd, *master, kPolicyGroups,
               c.arena.makeCell(kListContent));
      groups = fieldValue(c.arena, c.vd, *master, kPolicyGroups);
    }
    if (!groups) return;

    const auto mClone = c.arena.makeCell(std::string_view(token));
    const auto old    = c.arena.linked(c.profile, c.clone);
    zigzag::expectWritten(
        c.arena.link(c.profile, c.clone, DimVector::POS, mClone));
    if (old)
      zigzag::expectWritten(c.arena.link(mClone, c.clone, DimVector::POS, old));

    const auto memList = c.arena.makeCell(kListContent);
    zigzag::expectWritten(
        c.arena.link(memList, c.vd.grab, DimVector::POS, mClone));

    const auto g = c.arena.makeCell(kGroupRecordName);
    setField(c.arena, c.vd, g, kGroupId,
             c.arena.makeCell(std::string_view("sample-g0")));
    setField(c.arena, c.vd, g, kGroupDomain,
             c.arena.makeCell(std::string_view(predName)));
    setField(c.arena, c.vd, g, kGroupEpoch,
             c.arena.makeScalarCell(std::int64_t{1}));
    setField(c.arena, c.vd, g, kGroupRho, c.arena.makeScalarCell(0.25));
    setField(c.arena, c.vd, g, kGroupAuditIssuer,
             c.arena.makeCell(std::string_view(std::string(64, 'e'))));
    setField(c.arena, c.vd, g, kGroupAuditGrant,
             c.arena.makeCell(std::string_view("grant-g0")));
    setField(c.arena, c.vd, g, kGroupAuditSeq,
             c.arena.makeScalarCell(std::int64_t{1}));
    setField(c.arena, c.vd, g, kGroupAuditWall, c.arena.makeScalarCell(100.25));
    setField(c.arena, c.vd, g, kGroupMembers, memList);

    if (const auto first = c.arena.linked(*groups, c.vd.grab)) {
      zigzag::expectWritten(
          c.arena.link(zigzag::rankTail(c.arena, *first, c.vd.step), c.vd.step,
                       DimVector::POS, g));
    } else {
      zigzag::expectWritten(
          c.arena.link(*groups, c.vd.grab, DimVector::POS, g));
    }
    return;
  }
}

// -- Constants each entry covers, by C++ name --------------------------------

constexpr std::array<std::string_view, 0> kNoFields{};
constexpr std::array kProfileScalarFields{
    kProfileIncarnation, kProfileFaulted,         kProfileRejectionStreak,
    kProfileRejectCount, kProfileContentRefusals, kProfileRefusedCount,
    kProfileLastRefusal, kProfileRetired};
constexpr std::array kLivenessFields{kProfileLastReceive, kProfileLastContact,
                                     kProfileLivenessInstance};
constexpr std::array kSilenceFields{kProfileSilent, kProfileSilentSince,
                                    kProfileSilentCause};
constexpr std::array kStreamLivenessFields{kStreamReceived, kStreamStale};
constexpr std::array kStreamFreezeFields{kStreamFrozen, kStreamFrozenUntil};
constexpr std::array kStreamFields{kProfileStreams};
// The stream record's own field, not a profile's: a distinct `where` below
// keeps it out of `ownsProfileField`.
constexpr std::array kStreamClockFields{kStreamClockInstance};
constexpr std::array kSignedTimeFields{kObsAcquiredDevice, kObsSentDevice,
                                       kObsDeviceUncertainty};
constexpr std::array kDedupFields{kProfileDedup};
constexpr std::array kHealthScalarFields{
    kProfileResetEpoch,  kProfileActionSeq,           kProfileFaultSeq,
    kProfileHealthCells, kProfileHealthRefusedWeight, kProfileHealthWeight};
constexpr std::array kReportFloorFields{kProfileReportFloor};
constexpr std::array kReasonFields{
    kProfileReasons,    kReasonKind,  kReasonCode,
    kReasonOrigin,      kReasonGrant, kReasonIssuer,
    kReasonIncarnation, kReasonWall,  kReasonFreeze};
constexpr std::array kActionFields{kProfileActions, kActionSeq, kActionCount,
                                   kActionRemoved};
constexpr std::array kRecordFields{kObsStatus,
                                   kObsVerdict,
                                   kObsVerdictEpoch,
                                   kObsVerdictRevisions,
                                   kObsPinned,
                                   kObsProfile,
                                   kObsHealth,
                                   kObsHealthFraction,
                                   kObsPredicate,
                                   kObsSource,
                                   kObsTuple,
                                   kObsIncarnation,
                                   kObsEventId,
                                   kObsDigest,
                                   kObsSequence,
                                   kObsAcquiredAt,
                                   kObsAcquiredUncertainty,
                                   kObsClockBasis,
                                   kObsClockEpoch,
                                   kObsClockMappingVersion,
                                   kObsFrame,
                                   kObsUnits,
                                   kObsReceivedSteady,
                                   kObsReceivedWall,
                                   kObsVariance,
                                   kObsRelayedBy,
                                   kObsVersion,
                                   kObsDomain,
                                   kObsModel,
                                   kObsModelEpoch,
                                   kObsCalibrationEpoch,
                                   kObsFeatureSchema,
                                   kObsFeatures,
                                   kObsClockInstance,
                                   kObsRetiredBy};

// The extended predicate policy master (I4-1a, i4-d2-design.md §3.1 & §9.3).
constexpr std::array kDomainPolicyFields{kPolicyEncodingField, kPolicySignature,
                                         kPolicyHash, kPolicyDomain};
constexpr std::array kGroupEpochFields{kPolicyGroupEpoch};
constexpr std::array kGroupListFields{
    kPolicyGroups,   kGroupId,          kGroupDomain,     kGroupEpoch,
    kGroupRho,       kGroupAuditIssuer, kGroupAuditGrant, kGroupAuditSeq,
    kGroupAuditWall, kGroupMembers};
// Shape 2 headers, counters, calibration and stamps (I4-1b, §9.3).
constexpr std::array kStateVersionFields{kStateVersionHeaderName,
                                         kStateVersionField};
constexpr std::array kTurnCounterFields{kTurnCounterRecordName,
                                        kTurnCounterField};
constexpr std::array kLedgerCounterFields{kLedgerCounterRecordName,
                                          kLedgerCounterField};
constexpr std::array kCalibFields{kCalibPrincipal,   kCalibPredicate,
                                  kCalibDomain,      kCalibCalibrationEpoch,
                                  kCalibModelEpoch,  kCalibFeatureSchema,
                                  kCalibKeyHash,     kCalibPolicyView,
                                  kCalibAlpha,       kCalibBeta,
                                  kCalibLabelCount,  kCalibNextOrdinal,
                                  kCalibLedgerCells, kCalibCountedCodesVersion,
                                  kCalibLedger,      kCalibGateRejected,
                                  kCalibGateEvents,  kCalibWeights,
                                  kCalibBias,        kCalibNormalizer};
constexpr std::array kProfileGateFields{
    kProfileGateRejectedFast, kProfileGateEventsFast, kProfileGateRejectedSlow,
    kProfileGateEventsSlow};
constexpr std::array kObsCountedVerFields{kObsCountedCodesVersion};
constexpr std::array kObsFrozenFields{kObsFrozen};
// Label ledger & verification versions (`I5-1a`, `i4-d2-design.md` §5.1).
constexpr std::array kLabelLedgerFields{kLedgerTargetObsId,
                                        kLedgerTargetVersion,
                                        kLedgerCalibrationEpoch,
                                        kLedgerModelEpoch,
                                        kLedgerFeatureSchema,
                                        kLedgerEffectiveId,
                                        kLedgerY,
                                        kLedgerQ,
                                        kLedgerOrdinal,
                                        kLedgerEvidenceRef,
                                        kLedgerPredecessor,
                                        kLedgerFeatures};
constexpr std::array kVerVerFields{
    kVerVerEvidenceRef, kVerVerIssuer, kVerVerIncarnation, kVerVerSequence,
    kVerVerAction,      kVerVerWall,   kVerVerGrantId};
// The audience record (I3-3a2): its name and its one field.
constexpr std::array kAudienceFields{kAudienceRecordName, kAudienceTokenField};
// The clock lineage (I3-3b2): the record, its list and a segment's fields.
constexpr std::array kLineageFields{
    kLineageRecordName, kLineageSegments, kLineageSegmentName, kSegInstance,
    kSegStartSteady,    kSegAnchorSteady, kSegAnchorWall,      kSegAnchorSync};

constexpr std::array<OwnedStructure, 33> kOwned{{
    {"agent.shape_header",
     "d.epistemic",
     "agent header",
     kNoFields,
     Fate::Derived,
     Fate::Derived,
     {},
     1,
     populateNothing},
    // Written by the first bind's source-change turn, which every populated
    // fixture runs, so it needs no sample of its own.
    {"agent.audience",
     "d.epistemic",
     "agent rank",
     kAudienceFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateNothing},
    // Written by the first bind's clock turn, which every populated fixture
    // runs, so it needs no sample of its own. A resume carries it whole and the
    // new instance's first control turn appends that instance's segment; the
    // routine's eviction keeps it within the destination's bound.
    {"agent.clock_lineage",
     "d.epistemic",
     "agent rank",
     kLineageFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateNothing},
    {"agent.profiles",
     "d.trust",
     "agent rank",
     kNoFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateNothing},
    {"profile.scalars",
     "d.vars",
     "profile field",
     kProfileScalarFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateScalars},
    // Stamps of the old executor's steady clock. A resume carries them whole
    // and the new instance's first control turn rebases them through
    // `rtClockRebase`, or marks the profile silent with cause `rebase` (5.4).
    {"profile.liveness",
     "d.vars",
     "profile field",
     kLivenessFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateLiveness},
    {"profile.silence",
     "d.vars",
     "profile field",
     kSilenceFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateSilence},
    {"profile.streams",
     "d.vars",
     "profile field",
     kStreamFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateStreams},
    {"stream.clock",
     "d.vars",
     "stream field",
     kStreamClockFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateStreamClock},
    {"stream.liveness",
     "d.vars",
     "stream field",
     kStreamLivenessFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateStreamLiveness},
    {"stream.freeze",
     "d.vars",
     "stream field",
     kStreamFreezeFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateStreamFreeze},
    {"profile.dedup",
     "d.vars",
     "profile list",
     kDedupFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateDedup},
    {"profile.views",
     "d.clone",
     "profile rank",
     kNoFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateViews},
    {"profile.health_scalars",
     "d.vars",
     "profile field",
     kHealthScalarFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateHealthScalars},
    {"profile.report_floor",
     "d.vars",
     "profile field",
     kReportFloorFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateReportFloor},
    {"profile.reasons",
     "d.vars",
     "profile list",
     kReasonFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateReasons},
    {"profile.actions",
     "d.vars",
     "profile list",
     kActionFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateActions},
    {"support.history",
     "d.epistemic",
     "support rank",
     kNoFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateHistory},
    {"record.fields",
     "d.vars",
     "record field",
     kRecordFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateRecordFields},
    {"record.signed_time",
     "d.vars",
     "record field",
     kSignedTimeFields,
     Fate::Carried,
     Fate::Carried,
     {},
     1,
     populateSignedTime},
    {"epistemic_state_version",
     "d.epistemic",
     "agent header",
     kStateVersionFields,
     Fate::Derived,
     Fate::Derived,
     {},
     2,
     populateNothing},
    {"actor_turn_counter",
     "d.epistemic",
     "agent rank",
     kTurnCounterFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateNothing},
    {"actor_ledger_entries",
     "d.epistemic",
     "agent rank",
     kLedgerCounterFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateNothing},
    {"calibration_record",
     "d.epistemic",
     "profile rank",
     kCalibFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateCalibration},
    {"profile.retired_chain",
     "d.trust",
     "calibration rank",
     kNoFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateRetiredChain},
    {"profile_gate_counters",
     "d.vars",
     "profile field",
     kProfileGateFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateProfileGateCounters},
    {"observation_counted_ver",
     "d.vars",
     "record field",
     kObsCountedVerFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateNothing},
    {"observation_frozen_stamp",
     "d.vars",
     "record field",
     kObsFrozenFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateFrozenStamp},
    {"domain_policy_record",
     "d.epistemic",
     "predicate master",
     kDomainPolicyFields,
     Fate::Derived,
     Fate::Derived,
     {},
     2,
     populateNothing},
    {"dependence_group_epoch",
     "d.epistemic",
     "predicate master",
     kGroupEpochFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateNothing},
    {"dependence_groups",
     "d.epistemic",
     "predicate master",
     kGroupListFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateDependenceGroups},
    {"label_ledger",
     "d.epistemic",
     "calibration rank",
     kLabelLedgerFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateLabelLedger},
    {"verification_versions",
     "d.epistemic",
     "agent rank",
     kVerVerFields,
     Fate::Carried,
     Fate::Carried,
     {},
     2,
     populateVerificationVersions},
}};

constexpr std::array kNotOwned{
    NotOwnedDimension{"d.behavior",
                      "a mounted behavior; the schema road reconciles it"},
    NotOwnedDimension{"d.skill",
                      "a mounted skill; the schema road reconciles it"},
    NotOwnedDimension{"d.capacity", "static program structure"},
    NotOwnedDimension{"d.space",
                      "hosted spaces are carried by the generic copiers"},
    NotOwnedDimension{"d.member",
                      "hosted spaces are carried by the generic copiers"},
    NotOwnedDimension{"d.holon", "children are carried by the generic copiers"},
    NotOwnedDimension{"d.intention", "refused for an arbitrating agent (A12)"},
    NotOwnedDimension{"d.subgoal", "refused with its intention"},
    NotOwnedDimension{"d.outbox", "staged effects refuse the schema road"},
    NotOwnedDimension{"d.belief", "predicates are the new program's cells"},
    NotOwnedDimension{"d.pending", "a settle in flight refuses a checkpoint"},
    NotOwnedDimension{"d.source", "supports are carried with their clauses"},
    NotOwnedDimension{"d.extends", "static program structure"},
    NotOwnedDimension{"d.scan", "derived by the runtime each turn"},
};

constexpr std::array kHost{
    HostStateRow{"bindings, aliases",
                 "kept; D3 refuses what would make them stale",
                 "lost; the host rebinds and the arena's incarnation floor "
                 "refuses a lower one"},
    HostStateRow{"floors", "kept",
                 "lost; relearned from the first stale advance turn"},
    HostStateRow{
        "outcomes, changes", "kept",
        "lost; a resend meets the arena's dedup window and answers Duplicate"},
    HostStateRow{"queued, queuedBy, queuedVia, inFlight",
                 "zero at quiescence, asserted", "lost"},
    HostStateRow{"charges, uncounted, refusedWhileFaulted",
                 "kept; counts of refusals decided before the swap", "lost"},
    HostStateRow{"marks (estimator replay marks)", "kept",
                 "lost; one replay can count again"},
    HostStateRow{"healthGrants", "kept; they name the pid and principal",
                 "lost; operators re-grant"},
    HostStateRow{"dependenceGrants", "kept; they name the pid and predicate",
                 "lost; operators re-grant"},
    HostStateRow{"dependenceOutcomes",
                 "kept; dependenceOutcome(receipt) still answers",
                 "lost with the executor"},
    HostStateRow{"ledgerOutcomes", "kept; ledgerOutcome(receipt) still answers",
                 "lost with the executor"},
    HostStateRow{"report vocabulary (executor)", "kept",
                 "lost; the host reloads its configuration"},
    HostStateRow{"lastReportCommit, highestVerified (executor)", "kept",
                 "lost; the arena's report_floor carries"},
    HostStateRow{"resetMarks", "kept; they order readings across the swap",
                 "lost; the arena's reset_epoch is authoritative"},
    HostStateRow{"pendingHealth_", "zero for the pid at quiescence",
                 "refused earlier by checkpoint"},
    HostStateRow{"healthOutcomeRing_",
                 "kept; healthOutcome(receipt) still answers",
                 "lost with the executor"},
    HostStateRow{"healthActionSeq_", "kept; it numbers audit records only",
                 "restarts at 1; the profile's action_seq carries"},
    HostStateRow{"latched (latch cache)", "cleared after the commit",
                 "the new executor's, empty"},
    HostStateRow{"last_receive, last_contact, silent, stale (arena)", "kept",
                 "carried; the first control turn of the new instance rebases "
                 "the stamps, or marks the profile silent with cause rebase"},
    HostStateRow{"deadline heap, last fresh time, silence mirror (executor)",
                 "kept",
                 "lost; the first deadline is the rebased arena stamp plus the "
                 "expectation, read once the rebase turn commits"},
    HostStateRow{"excitation declarations (executor)", "kept",
                 "lost; freeze detection pauses until declared again"},
    HostStateRow{"clockInstance, wallSynchronised", "the executor's own",
                 "the new executor's own"},
    HostStateRow{"audit sink, nextHealthCounter_", "the executor's, kept",
                 "the new executor's"},
    HostStateRow{"queued health actions and readings", "refuse the upgrade",
                 "refused earlier by checkpoint"},
    HostStateRow{"admission record", "kept until resumeAdmission or its ttl",
                 "not applicable"},
    HostStateRow{"source table (signed adapter)", "kept",
                 "lost; the host reloads its configuration and rebinds"},
    HostStateRow{"clock mappings (signed adapter)", "kept",
                 "lost; UnknownClockMapping until re-paired; versions restart "
                 "under the new instance"},
    HostStateRow{"pending clock challenges (signed adapter)", "kept",
                 "lost; UnknownClockMapping until re-paired; versions restart "
                 "under the new instance"},
    HostStateRow{"clock anchor, jump generation, lineage actors (executor)",
                 "kept; the instance is unchanged",
                 "lost; the new instance's first bind queues its segment, and "
                 "the arena's lineage carries the old ones"},
    HostStateRow{"clockPending (signed adapter)", "kept",
                 "lost with the mappings it describes"},
    HostStateRow{"audience mirror (executor and adapter)", "kept",
                 "cleared; re-read from the arena at the first committed "
                 "source change"},
    HostStateRow{"delegation cache, wall high-water mark", "kept",
                 "lost; the next message re-validates and the mark restarts"},
    HostStateRow{"revocation registry", "kept",
                 "reloaded from the ledger; fail-closed until ready()"},
    HostStateRow{"heartbeat and report floors, observation rings", "kept",
                 "lost; replays fall through to the arena's floors and dedup"},
    HostStateRow{"per-peer budgets, pending settles", "kept", "lost"},
    HostStateRow{
        "time-class fractions, shared-time-source windows", "kept",
        "lost; diagnostics only, they decide nothing and relearn from traffic"},
    HostStateRow{
        "flights, requests, schedule",
        "flights and requests refuse the schema road; schedule recomputed",
        "rebuilt; pending requests fail as migrated"},
};

bool contains(std::span<const std::string_view> names, std::string_view name) {
  return std::ranges::find(names, name) != names.end();
}

} // namespace

std::span<const OwnedStructure> allOwnedStructures() noexcept { return kOwned; }
std::span<const NotOwnedDimension> notOwnedDimensions() noexcept {
  return kNotOwned;
}
std::span<const HostStateRow> hostState() noexcept { return kHost; }

bool ownsProfileField(const std::string_view name) noexcept {
  return std::ranges::any_of(kOwned, [&](const OwnedStructure &entry) {
    return (entry.where == "profile field" || entry.where == "profile list") &&
           contains(entry.fields, name);
  });
}

bool ownsRecordField(const std::string_view name) noexcept {
  return std::ranges::any_of(kOwned, [&](const OwnedStructure &entry) {
    return entry.where == "record field" && contains(entry.fields, name);
  });
}

bool ownsCalibField(const std::string_view name) noexcept {
  return std::ranges::any_of(kOwned, [&](const OwnedStructure &entry) {
    return entry.where == "profile rank" && contains(entry.fields, name);
  });
}

bool ownsLedgerField(const std::string_view name) noexcept {
  return std::ranges::any_of(kOwned, [&](const OwnedStructure &entry) {
    return entry.id == "label_ledger" && contains(entry.fields, name);
  });
}

bool ownsVerVerField(const std::string_view name) noexcept {
  return std::ranges::any_of(kOwned, [&](const OwnedStructure &entry) {
    return entry.id == "verification_versions" && contains(entry.fields, name);
  });
}

bool ownsGroupField(const std::string_view name) noexcept {
  return name != kPolicyGroups &&
         std::ranges::any_of(kOwned, [&](const OwnedStructure &entry) {
           return entry.id == "dependence_groups" &&
                  contains(entry.fields, name);
         });
}

bool ownsDimension(const std::string_view name) noexcept {
  static constexpr std::array valueDims{
      std::string_view{"d.vars"}, std::string_view{"d.values"},
      std::string_view{"d.grab"}, std::string_view{"d.step"}};
  return contains(valueDims, name) ||
         std::ranges::any_of(kOwned, [&](const OwnedStructure &entry) {
           return entry.dimension == name;
         });
}

} // namespace xanadu::vagent::runtime
