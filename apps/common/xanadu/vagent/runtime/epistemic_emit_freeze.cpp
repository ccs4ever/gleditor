/**
 * @file epistemic_emit_freeze.cpp
 * @brief Emitters for freeze by declaration and inactive-profile pruning
 *        (P19 I3-3c2, `i3-3-design.md` 5.5 and 5.6).
 *
 * Vortex IR and not C++ (design 11): window evaluation, the majority guard,
 * `stream.frozen` / `stream.frozen_until`, clear-on-movement, and victim
 * selection/retirement during pruning are all arena state transitions that a
 * checkpoint carries and that run atomically inside their turns.
 */
#include <algorithm>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "common/xanadu/vagent/runtime/compiler_gen.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_calibration.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_liveness.hpp"

namespace xanadu::vagent::runtime::codegen {

namespace {

std::vector<std::size_t> floatArgSlots(const std::vector<Ty> &argTys,
                                       const std::size_t nkeys) {
  std::vector<std::size_t> slots;
  for (std::size_t i = nkeys; i < argTys.size(); ++i)
    if (argTys[i].k == Ty::K::Float) slots.push_back(i);
  return slots;
}

} // namespace

/// a0 = the `$turn.freeze_check` record.
///
/// Dispatches across arbitrated predicates with at least one non-key Float
/// argument (discrete predicates return evaluated=0, candidates=0,
/// unconfirmed=false). Evaluates each excited stream over matching records in
/// `[window_start, window_end]`, applies the majority guard, and either marks
/// `unconfirmed` without flagging any stream or sets `stream.frozen = true`
/// and `stream.frozen_until = max(existing, until)`.
void Gen::emitRtFreezeCheck() {
  beginInternal(*rtFreezeCheck_);
  const auto &vars   = core_.dims().vars;
  const auto &values = core_.dims().values;
  const auto &clone  = core_.dims().clone;

  const CellRef rec = reg(), pred = reg(), winStart = reg(), winEnd = reg(),
                minReadings = reg(), majority = reg(), inst = reg(),
                streams = reg(), evaluated = reg(), candidates = reg(),
                unconfirmed = reg(), predIdx = reg(), eq = reg(),
                didMutate = reg();
  const CellRef writeOut  = newLabel();

  mov(S(rec), S(a0_));
  movC(evaluated, zero_);
  movC(candidates, zero_);
  movC(unconfirmed, false_);
  movC(didMutate, false_);

  const auto find = [&](CellRef record, std::string_view name, CellRef out) {
    mov(S(a0_), S(record));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };
  const auto holdsTrue = [&](CellRef cell, CellRef out) {
    const CellRef no = newLabel();
    movC(out, false_);
    branchIfZero(cell, no);
    emit(OpcodeKind::Eq, "", {D(cell), S(true_)}, {out});
    place(no);
  };

  struct ContPred {
    std::string name;
    CellRef cell{};
    std::size_t nkeys{0};
    std::vector<std::size_t> slots;
  };
  std::vector<ContPred> contPreds;
  for (const auto &[name, info] : preds_) {
    if (!info.arbitrated) continue;
    auto slots = floatArgSlots(info.argTys, info.nkeys);
    if (!slots.empty())
      contPreds.push_back({name, info.cell, info.nkeys, std::move(slots)});
  }
  if (contPreds.empty()) {
    jump(writeOut);
  } else {
    const bool hasKeyless = std::ranges::any_of(
        contPreds, [](const ContPred &p) { return p.nkeys == 0; });
    const bool hasKeyed = std::ranges::any_of(
        contPreds, [](const ContPred &p) { return p.nkeys > 0; });
    // `$turn.freeze_check` fields arrive in fixed host order (predicate,
    // window_start, window_end, min_readings, majority, instance, streams).
    {
      const CellRef rf = reg();
      mov(S(rf), S(rd(D(rec), vars))); // kRecordMarker
      branchIfZero(rf, writeOut);
      for (const CellRef out :
           {pred, winStart, winEnd, minReadings, majority, inst, streams}) {
        mov(S(rf), S(rd(D(rf), vars)));
        branchIfZero(rf, writeOut);
        mov(S(out), S(rd(D(rf), values)));
        branchIfZero(out, writeOut);
      }
    }

    const CellRef predCell    = hasKeyed ? reg() : CellRef{};
    const CellRef predKeyed   = (hasKeyless && hasKeyed) ? reg() : CellRef{};
    const CellRef matchedPred = newLabel();
    for (std::size_t i = 0; i < contPreds.size(); ++i) {
      const CellRef tryNext = newLabel();
      emit(OpcodeKind::Eq, "", {D(pred), S(cStr(contPreds[i].name))}, {eq});
      requireTrue(eq, tryNext);
      movC(predIdx, cInt(static_cast<std::int64_t>(i)));
      if (hasKeyed && contPreds[i].nkeys > 0)
        loadRef(predCell, contPreds[i].cell);
      if (hasKeyless && hasKeyed)
        movC(predKeyed, contPreds[i].nkeys > 0 ? true_ : false_);
      jump(matchedPred);
      place(tryNext);
    }
    jump(writeOut);
    place(matchedPred);

    const CellRef sf = reg(), item = reg(), src = reg(), minCh = reg(),
                  itemUntil = reg(), prof = reg(), same = reg(), vc = reg(),
                  flag = reg(), profInc = reg(), profReset = reg(),
                  srec = reg(), stream = reg();
    const CellRef v     = hasKeyless ? reg() : CellRef{};
    const CellRef cl    = hasKeyed ? reg() : CellRef{},
                  sp    = hasKeyed ? reg() : CellRef{},
                  r     = hasKeyed ? reg() : CellRef{};
    const CellRef count = reg(), hasFirst = reg(), minSteady = reg(),
                  moved = reg(), recTuple = reg(), recSteady = reg(),
                  recOk = reg(), tf = reg(), val = reg(), isEarlier = reg(),
                  diff = reg(), streamEval = reg(), streamFrozen = reg();
    std::size_t maxSlots = 0;
    for (const auto &cp : contPreds)
      maxSlots = std::max(maxSlots, cp.slots.size());
    std::vector<CellRef> firstVals, minVals, maxVals;
    firstVals.reserve(maxSlots);
    minVals.reserve(maxSlots);
    maxVals.reserve(maxSlots);
    for (std::size_t s = 0; s < maxSlots; ++s) {
      firstVals.push_back(reg());
      minVals.push_back(reg());
      maxVals.push_back(reg());
    }
    const CellRef subFindProf       = newLabel();
    const CellRef subMatchFromClone = hasKeyless ? newLabel() : CellRef{};
    const CellRef subMatchFromRec   = hasKeyed ? newLabel() : CellRef{};
    const CellRef subAccumRec       = newLabel();
    const CellRef subCheckMoved     = newLabel();

    // -- Pass 1: single-pass evaluation per excited stream using the exact
    //    identity max_i |v_i - v_0| = max(max_i v_i - v_0, v_0 - min_i v_i).
    //    Keyless predicates walk `prof + d.clone`; keyed predicates walk
    //    `predCell + d.clause -> d.source (matching prof) -> d.epistemic`
    //    so distinct keys are evaluated independently (ML-3).
    const CellRef p1Loop = newLabel(), p1Done = newLabel(), p1Next = newLabel();
    mov(S(sf), S(rd(D(streams), vars)));
    place(p1Loop);
    mov(S(sf), S(rd(D(sf), vars)));
    branchIfZero(sf, p1Done);
    mov(S(item), S(rd(D(sf), values)));
    // Each stream entry arrives in fixed order: source, min_change,
    // frozen_until (and flagged appended on candidates).
    mov(S(tf), S(rd(D(item), vars)));
    branchIfZero(tf, p1Next);
    for (const CellRef out : {src, minCh, itemUntil}) {
      mov(S(tf), S(rd(D(tf), vars)));
      branchIfZero(tf, p1Next);
      mov(S(out), S(rd(D(tf), values)));
      branchIfZero(out, p1Next);
    }

    callLabel(subFindProf);
    branchIfZero(prof, p1Next);
    find(prof, kProfileRetired, vc);
    holdsTrue(vc, flag);
    branch(S(flag), p1Next);
    find(prof, kProfileFaulted, vc);
    holdsTrue(vc, flag);
    branch(S(flag), p1Next);
    find(prof, kProfileIncarnation, profInc);
    branchIfZero(profInc, p1Next);
    find(prof, kProfileResetEpoch, profReset);
    find(prof, kProfileStreams, srec);
    branchIfZero(srec, p1Next);
    mov(S(a0_), S(srec));
    mov(S(a1_), D(pred));
    callLabel(rtFindText_);
    mov(S(stream), S(r0_));
    branchIfZero(stream, p1Next);

    movC(streamEval, false_);
    movC(streamFrozen, false_);
    const CellRef streamDone = newLabel();
    const CellRef keyedPath = (hasKeyless && hasKeyed) ? newLabel() : CellRef{};
    if (hasKeyless && hasKeyed) branch(S(predKeyed), keyedPath);

    if (hasKeyless) {
      movC(count, zero_);
      movC(hasFirst, false_);
      movC(minSteady, zero_);
      const CellRef rLoop = newLabel(), rDone = newLabel(), rSkip = newLabel();
      mov(S(v), S(rd(D(prof), clone)));
      place(rLoop);
      branchIfZero(v, rDone);
      callLabel(subMatchFromClone);
      requireTrue(recOk, rSkip);
      callLabel(subAccumRec);
      place(rSkip);
      mov(S(v), S(rd(D(v), clone)));
      jump(rLoop);
      place(rDone);
      emit(OpcodeKind::Gte, "", {S(count), D(minReadings)}, {flag});
      requireTrue(flag, streamDone);
      movC(streamEval, true_);
      callLabel(subCheckMoved);
      branch(S(moved), streamDone);
      movC(streamFrozen, true_);
      if (hasKeyed) jump(streamDone);
    }

    if (hasKeyed) {
      if (hasKeyless) place(keyedPath);
      const CellRef clLoop = newLabel(), clNext = newLabel(),
                    spLoop = newLabel(), spNext = newLabel(),
                    kLoop = newLabel(), kDone = newLabel(), kSkip = newLabel();
      mov(S(cl), S(rd(D(predCell), core_.dims().clause)));
      place(clLoop);
      branchIfZero(cl, streamDone);
      mov(S(sp), S(rd(D(cl), dims_.source)));
      place(spLoop);
      branchIfZero(sp, clNext);
      textEq(D(sp), D(prof), same);
      requireTrue(same, spNext);
      movC(count, zero_);
      movC(hasFirst, false_);
      movC(minSteady, zero_);
      mov(S(r), S(rd(D(sp), dims_.epistemic)));
      place(kLoop);
      branchIfZero(r, kDone);
      callLabel(subMatchFromRec);
      requireTrue(recOk, kSkip);
      callLabel(subAccumRec);
      place(kSkip);
      mov(S(r), S(rd(D(r), dims_.epistemic)));
      jump(kLoop);
      place(kDone);
      emit(OpcodeKind::Gte, "", {S(count), D(minReadings)}, {flag});
      requireTrue(flag, spNext);
      movC(streamEval, true_);
      callLabel(subCheckMoved);
      branch(S(moved), spNext);
      movC(streamFrozen, true_);
      jump(streamDone);
      place(spNext);
      mov(S(sp), S(rd(D(sp), dims_.source)));
      jump(spLoop);
      place(clNext);
      mov(S(cl), S(rd(D(cl), core_.dims().clause)));
      jump(clLoop);
    }

    place(streamDone);
    requireTrue(streamEval, p1Next);
    emit(OpcodeKind::Add, "", {S(evaluated), S(one_)}, {evaluated});
    requireTrue(streamFrozen, p1Next);
    emit(OpcodeKind::Add, "", {S(candidates), S(one_)}, {candidates});
    putScalar(item, kFreezeFlagged, S(true_));
    place(p1Next);
    jump(p1Loop);
    place(p1Done);

    // -- Majority guard (design 5.5): evaluated >= 2 && candidates / eval >= M.
    {
      const CellRef okMaj = newLabel();
      const CellRef evalF = reg(), candF = reg(), ratio = reg();
      emit(OpcodeKind::Gte, "", {S(evaluated), S(cInt(2))}, {flag});
      requireTrue(flag, okMaj);
      emit(OpcodeKind::Add, "", {S(evaluated), S(cFloat(0.0))}, {evalF});
      emit(OpcodeKind::Add, "", {S(candidates), S(cFloat(0.0))}, {candF});
      emit(OpcodeKind::Div, "", {S(candF), S(evalF)}, {ratio});
      emit(OpcodeKind::Gte, "", {S(ratio), D(majority)}, {flag});
      requireTrue(flag, okMaj);
      movC(unconfirmed, true_);
      place(okMaj);
    }

    // -- Pass 2: clear tentative marks on unconfirmed, else apply stream flags.
    branchIfZero(candidates, writeOut);
    const CellRef p2Loop = newLabel(), p2Done = newLabel(), p2Next = newLabel();
    mov(S(sf), S(rd(D(streams), vars)));
    place(p2Loop);
    mov(S(sf), S(rd(D(sf), vars)));
    branchIfZero(sf, p2Done);
    mov(S(item), S(rd(D(sf), values)));
    mov(S(tf), S(rd(D(item), vars)));
    branchIfZero(tf, p2Next);
    for (const CellRef out : {src, minCh, itemUntil, vc}) {
      mov(S(tf), S(rd(D(tf), vars)));
      branchIfZero(tf, p2Next);
      mov(S(out), S(rd(D(tf), values)));
      branchIfZero(out, p2Next);
    }
    holdsTrue(vc, flag);
    requireTrue(flag, p2Next);
    {
      const CellRef doFlag = newLabel();
      requireTrue(unconfirmed, doFlag);
      mov(D(vc), S(false_));
      jump(p2Next);
      place(doFlag);
    }
    callLabel(subFindProf);
    branchIfZero(prof, p2Next);
    find(prof, kProfileStreams, srec);
    branchIfZero(srec, p2Next);
    mov(S(a0_), S(srec));
    mov(S(a1_), D(pred));
    callLabel(rtFindText_);
    mov(S(stream), S(r0_));
    branchIfZero(stream, p2Next);
    // I4-1b: setting `frozen` changes liveness flags; bump the epistemic-state
    // version here when `stream.frozen` transitions false -> true.
    {
      const CellRef curFrz = reg(), wasFrz = newLabel();
      find(stream, kStreamFrozen, curFrz);
      holdsTrue(curFrz, flag);
      branch(S(flag), wasFrz);
      movC(didMutate, true_);
      place(wasFrz);
    }
    putScalar(stream, kStreamFrozen, S(true_));
    {
      const CellRef existing = reg(), setFresh = newLabel(),
                    keepExisting = newLabel(), untilDone = newLabel();
      find(stream, kStreamFrozenUntil, existing);
      branchIfZero(existing, setFresh);
      emit(OpcodeKind::Gt, "", {D(itemUntil), D(existing)}, {flag});
      requireTrue(flag, keepExisting);
      mov(D(existing), D(itemUntil));
      jump(untilDone);
      place(keepExisting);
      mov(D(itemUntil), D(existing));
      jump(untilDone);
      place(setFresh);
      putScalar(stream, kStreamFrozenUntil, D(itemUntil));
      place(untilDone);
    }
    // `ML-5`: retroactively stamp `obs.frozen = true` on all retained
    // observation records of this stream in `[window_start, window_end]`.
    {
      find(prof, kProfileIncarnation, profInc);
      branchIfZero(profInc, p2Next);
      find(prof, kProfileResetEpoch, profReset);
      const auto stampObs = [&](CellRef obsCell) {
        const CellRef fz = reg(), already = newLabel();
        find(obsCell, kObsFrozen, fz);
        holdsTrue(fz, flag);
        branch(S(flag), already);
        putScalar(obsCell, kObsFrozen, S(true_));
        place(already);
      };
      const CellRef stampDone = newLabel();
      const CellRef stampKeyed =
          (hasKeyless && hasKeyed) ? newLabel() : CellRef{};
      if (hasKeyless && hasKeyed) branch(S(predKeyed), stampKeyed);
      if (hasKeyless) {
        const CellRef sLoop = newLabel(), sDone = newLabel(),
                      sSkip = newLabel();
        mov(S(v), S(rd(D(prof), clone)));
        place(sLoop);
        branchIfZero(v, sDone);
        callLabel(subMatchFromClone);
        requireTrue(recOk, sSkip);
        {
          const CellRef nm = reg(), obsCell = reg();
          mov(S(nm), S(rd(D(v), values, true)));
          headOf(nm, vars, obsCell);
          stampObs(obsCell);
        }
        place(sSkip);
        mov(S(v), S(rd(D(v), clone)));
        jump(sLoop);
        place(sDone);
        if (hasKeyed) jump(stampDone);
      }
      if (hasKeyed) {
        if (hasKeyless) place(stampKeyed);
        const CellRef clLoop = newLabel(), clNext = newLabel(),
                      spLoop = newLabel(), spNext = newLabel(),
                      kLoop = newLabel(), kDone = newLabel(),
                      kSkip = newLabel();
        mov(S(cl), S(rd(D(predCell), core_.dims().clause)));
        place(clLoop);
        branchIfZero(cl, stampDone);
        mov(S(sp), S(rd(D(cl), dims_.source)));
        place(spLoop);
        branchIfZero(sp, clNext);
        textEq(D(sp), D(prof), same);
        requireTrue(same, spNext);
        mov(S(r), S(rd(D(sp), dims_.epistemic)));
        place(kLoop);
        branchIfZero(r, kDone);
        callLabel(subMatchFromRec);
        requireTrue(recOk, kSkip);
        stampObs(r);
        place(kSkip);
        mov(S(r), S(rd(D(r), dims_.epistemic)));
        jump(kLoop);
        place(kDone);
        place(spNext);
        mov(S(sp), S(rd(D(sp), dims_.source)));
        jump(spLoop);
        place(clNext);
        mov(S(cl), S(rd(D(cl), core_.dims().clause)));
        jump(clLoop);
      }
      place(stampDone);
    }
    place(p2Next);
    jump(p2Loop);
    place(p2Done);

    jump(writeOut);

    // Local helper: `src` -> `prof` on `agentCell_ +d.trust` (or 0).
    place(subFindProf);
    {
      const CellRef scan = newLabel(), done = newLabel();
      mov(S(prof), S(rd(S(agentCell_), dims_.trust)));
      place(scan);
      branchIfZero(prof, done);
      textEq(D(prof), D(src), same);
      branch(S(same), done);
      mov(S(prof), S(rd(D(prof), dims_.trust)));
      jump(scan);
      place(done);
      ret();
    }

    // Local helper: accumulates one matched record (`recTuple`, `recSteady`)
    // into `count`, `minSteady`, `firstVals`, `minVals`, `maxVals`, `hasFirst`.
    place(subAccumRec);
    {
      emit(OpcodeKind::Add, "", {S(count), S(one_)}, {count});

      // Decide once whether this record is strictly earlier than minSteady.
      const CellRef firstInit = newLabel(), steadyChecked = newLabel();
      movC(isEarlier, false_);
      branchIfZero(hasFirst, firstInit);
      emit(OpcodeKind::Lt, "", {D(recSteady), D(minSteady)}, {isEarlier});
      requireTrue(isEarlier, steadyChecked);
      mov(S(minSteady), S(recSteady));
      jump(steadyChecked);
      place(firstInit);
      movC(isEarlier, true_);
      mov(S(minSteady), S(recSteady));
      place(steadyChecked);

      // Read every non-key Float slot positionally from `recTuple` and update
      // first/min/max in one pass.
      const CellRef slotsDone = newLabel();
      for (std::size_t i = 0; i < contPreds.size(); ++i) {
        const CellRef otherPred = newLabel();
        if (contPreds.size() > 1) {
          emit(OpcodeKind::Eq, "",
               {S(predIdx), S(cInt(static_cast<std::int64_t>(i)))}, {flag});
          requireTrue(flag, otherPred);
        }
        const auto &slots = contPreds[i].slots;
        mov(S(tf), S(rd(D(recTuple), vars))); // kRecordMarker
        std::size_t pos = 0;
        for (std::size_t s = 0; s < slots.size(); ++s) {
          const auto target    = slots[s];
          const CellRef noSlot = newLabel();
          for (; pos <= target; ++pos) {
            mov(S(tf), S(rd(D(tf), vars)));
            branchIfZero(tf, noSlot);
          }
          mov(S(val), S(rd(D(tf), values)));
          branchIfZero(val, noSlot);
          const CellRef seedSlot = newLabel(), slotDone = newLabel(),
                        chkMax = newLabel();
          branchIfZero(hasFirst, seedSlot);
          {
            const CellRef keepFirst = newLabel();
            requireTrue(isEarlier, keepFirst);
            mov(S(firstVals[s]), D(val));
            place(keepFirst);
          }
          emit(OpcodeKind::Lt, "", {D(val), S(minVals[s])}, {flag});
          requireTrue(flag, chkMax);
          mov(S(minVals[s]), D(val));
          place(chkMax);
          emit(OpcodeKind::Gt, "", {D(val), S(maxVals[s])}, {flag});
          requireTrue(flag, slotDone);
          mov(S(maxVals[s]), D(val));
          jump(slotDone);
          place(seedSlot);
          mov(S(firstVals[s]), D(val));
          mov(S(minVals[s]), D(val));
          mov(S(maxVals[s]), D(val));
          place(slotDone);
          place(noSlot);
        }
        if (contPreds.size() > 1) {
          jump(slotsDone);
          place(otherPred);
        }
      }
      place(slotsDone);
      movC(hasFirst, true_);
      ret();
    }

    // Local helper: checks whether any non-key Float slot of `predIdx` moved
    // at least `minCh` from its first value; sets `moved`.
    place(subCheckMoved);
    {
      movC(moved, false_);
      const CellRef movedDone = newLabel();
      for (std::size_t i = 0; i < contPreds.size(); ++i) {
        const CellRef otherPred = newLabel();
        if (contPreds.size() > 1) {
          emit(OpcodeKind::Eq, "",
               {S(predIdx), S(cInt(static_cast<std::int64_t>(i)))}, {flag});
          requireTrue(flag, otherPred);
        }
        for (std::size_t s = 0; s < contPreds[i].slots.size(); ++s) {
          const CellRef chkDown = newLabel(), nextSlot = newLabel();
          emit(OpcodeKind::Sub, "", {S(maxVals[s]), S(firstVals[s])}, {diff});
          emit(OpcodeKind::Gte, "", {S(diff), D(minCh)}, {flag});
          requireTrue(flag, chkDown);
          movC(moved, true_);
          jump(movedDone);
          place(chkDown);
          emit(OpcodeKind::Sub, "", {S(firstVals[s]), S(minVals[s])}, {diff});
          emit(OpcodeKind::Gte, "", {S(diff), D(minCh)}, {flag});
          requireTrue(flag, nextSlot);
          movC(moved, true_);
          jump(movedDone);
          place(nextSlot);
        }
        if (contPreds.size() > 1) {
          jump(movedDone);
          place(otherPred);
        }
      }
      place(movedDone);
      ret();
    }

    // Local helper: checks record from clone occurrence `v`
    // (`subMatchFromClone`) or directly from `d.epistemic` record `r`
    // (`subMatchFromRec`); sets `recOk`, `recTuple`, `recSteady`. Steps
    // positionally from `kObsProfile` along `kObservationOrder` via a compact
    // counter loop (keeping program scratch small) and walks the short
    // unordered tail once.
    {
      const CellRef f = reg(), steps = reg(), rVal = reg(), rInst = reg(),
                    rCal = reg(), mFlag = reg();
      const CellRef matchBody = newLabel(), fail = newLabel(),
                    subStep = newLabel(), tailLoop = newLabel(),
                    tailDone = newLabel(), tailNext = newLabel(),
                    chkInst = newLabel(), chkCal = newLabel(),
                    zeroEpoch = newLabel(), calOk = newLabel();

      constexpr auto kPosProfile = observationPosition(kObsProfile);
      constexpr auto kPosPred    = observationPosition(kObsPredicate);
      constexpr auto kPosTuple   = observationPosition(kObsTuple);
      constexpr auto kPosInc     = observationPosition(kObsIncarnation);
      constexpr auto kPosSteady  = observationPosition(kObsReceivedSteady);
      constexpr auto kPosWall    = observationPosition(kObsReceivedWall);
      static_assert(kPosProfile < kPosPred && kPosPred < kPosTuple &&
                    kPosTuple < kPosInc && kPosInc < kPosSteady &&
                    kPosSteady < kPosWall);

      if (hasKeyless) {
        place(subMatchFromClone);
        movC(recOk, false_);
        mov(S(f), S(rd(D(v), values, true))); // kObsProfile name cell
        if (hasKeyed) jump(matchBody);
      }
      if (hasKeyed) {
        place(subMatchFromRec);
        movC(recOk, false_);
        mov(S(f), S(r));
        movC(steps, cInt(static_cast<std::int64_t>(kPosProfile + 2)));
        callLabel(subStep);
      }
      place(matchBody);
      branchIfZero(f, fail);

      const auto stepBy = [&](std::size_t delta) {
        if (delta == 1) {
          mov(S(f), S(rd(D(f), vars)));
          branchIfZero(f, fail);
          return;
        }
        movC(steps, cInt(static_cast<std::int64_t>(delta)));
        callLabel(subStep);
        branchIfZero(f, fail);
      };

      stepBy(kPosPred - kPosProfile);
      mov(S(rVal), S(rd(D(f), values)));
      branchIfZero(rVal, fail);
      emit(OpcodeKind::Eq, "", {D(rVal), D(pred)}, {mFlag});
      requireTrue(mFlag, fail);

      stepBy(kPosTuple - kPosPred);
      mov(S(recTuple), S(rd(D(f), values)));
      branchIfZero(recTuple, fail);

      stepBy(kPosInc - kPosTuple);
      mov(S(rVal), S(rd(D(f), values)));
      branchIfZero(rVal, fail);
      emit(OpcodeKind::Eq, "", {D(rVal), D(profInc)}, {mFlag});
      requireTrue(mFlag, fail);

      stepBy(kPosSteady - kPosInc);
      mov(S(recSteady), S(rd(D(f), values)));
      branchIfZero(recSteady, fail);
      emit(OpcodeKind::Gte, "", {D(recSteady), D(winStart)}, {mFlag});
      requireTrue(mFlag, fail);
      emit(OpcodeKind::Lte, "", {D(recSteady), D(winEnd)}, {mFlag});
      requireTrue(mFlag, fail);

      stepBy(kPosWall - kPosSteady);
      // Walk the unordered tail once for retired_by, clock_instance, and
      // calibration_epoch.
      movC(rInst, zero_);
      movC(rCal, zero_);
      place(tailLoop);
      mov(S(f), S(rd(D(f), vars)));
      branchIfZero(f, tailDone);
      emit(OpcodeKind::Eq, "", {D(f), S(cStr(std::string(kObsRetiredBy)))},
           {mFlag});
      requireTrue(mFlag, chkInst);
      mov(S(rVal), S(rd(D(f), values)));
      branch(S(rVal), fail);
      jump(tailNext);
      place(chkInst);
      emit(OpcodeKind::Eq, "", {D(f), S(cStr(std::string(kObsClockInstance)))},
           {mFlag});
      requireTrue(mFlag, chkCal);
      mov(S(rInst), S(rd(D(f), values)));
      jump(tailNext);
      place(chkCal);
      emit(OpcodeKind::Eq, "",
           {D(f), S(cStr(std::string(kObsCalibrationEpoch)))}, {mFlag});
      requireTrue(mFlag, tailNext);
      mov(S(rCal), S(rd(D(f), values)));
      place(tailNext);
      jump(tailLoop);
      place(tailDone);

      branchIfZero(rInst, fail);
      textEq(D(rInst), D(inst), mFlag);
      requireTrue(mFlag, fail);

      branchIfZero(profReset, zeroEpoch);
      branchIfZero(rCal, fail);
      emit(OpcodeKind::Eq, "", {D(rCal), D(profReset)}, {mFlag});
      requireTrue(mFlag, fail);
      jump(calOk);
      place(zeroEpoch);
      branchIfZero(rCal, calOk);
      emit(OpcodeKind::Eq, "", {D(rCal), S(zero_)}, {mFlag});
      requireTrue(mFlag, fail);
      place(calOk);
      movC(recOk, true_);
      place(fail);
      ret();

      place(subStep);
      {
        const CellRef sLoop = newLabel(), sDone = newLabel();
        place(sLoop);
        branchIfZero(steps, sDone);
        mov(S(f), S(rd(D(f), vars)));
        branchIfZero(f, sDone);
        emit(OpcodeKind::Sub, "", {S(steps), S(one_)}, {steps});
        jump(sLoop);
        place(sDone);
        ret();
      }
    }
  }

  place(writeOut);
  putScalar(rec, kFreezeEvaluated, S(evaluated));
  putScalar(rec, kFreezeCandidates, S(candidates));
  putScalar(rec, kFreezeUnconfirmed, S(unconfirmed));
  mov(S(r0_), S(didMutate));
  ret();
}

void Gen::emitObsFrozenStamp(const CellRef prof, const CellRef stream,
                             const CellRef rec) {
  const auto find = [&](CellRef owner, std::string_view name, CellRef out) {
    mov(S(a0_), S(owner));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };
  const CellRef stamp = newLabel(), done = newLabel(), eq = reg();
  // 1. Active excitation freeze on the stream (`stream.frozen == true`).
  {
    const CellRef frz = reg(), notStream = newLabel();
    branchIfZero(stream, notStream);
    find(stream, kStreamFrozen, frz);
    branchIfZero(frz, notStream);
    emit(OpcodeKind::Eq, "sfrz?", {D(frz), S(true_)}, {eq});
    branch(S(eq), stamp);
    place(notStream);
  }
  // 2. Active telemetry `kReasonFreeze` reason on the profile (`ML-5`).
  {
    const CellRef reasons = reg(), e = reg(), orig = reg(), frz = reg();
    const CellRef loop = newLabel(), next = newLabel();
    find(prof, kProfileReasons, reasons);
    branchIfZero(reasons, done);
    mov(S(e), S(rd(D(reasons), core_.dims().grab)));
    place(loop);
    branchIfZero(e, done);
    find(e, kReasonOrigin, orig);
    branchIfZero(orig, next);
    emit(OpcodeKind::Eq, "dev?",
         {D(orig), S(cStr(std::string(kReasonOriginDevice)))}, {eq});
    requireTrue(eq, next);
    find(e, kReasonFreeze, frz);
    branchIfZero(frz, next);
    emit(OpcodeKind::Eq, "rfrz?", {D(frz), S(true_)}, {eq});
    branch(S(eq), stamp);
    place(next);
    mov(S(e), S(rd(D(e), core_.dims().step)));
    jump(loop);
  }
  place(stamp);
  putScalar(rec, kObsFrozen, S(true_));
  place(done);
}

/// Inline in `emitObserve` before retiring the previous current record @p prev:
/// if @p stream is frozen and `freeze_min_change` is present and any non-key
/// Float argument moved by at least `freeze_min_change`, clears `frozen` and
/// `frozen_until`.
void Gen::emitFreezeClearOnMovement(const PredInfo &info, const CellRef stream,
                                    const CellRef prev, const CellRef newTuple,
                                    const CellRef ingest) {
  const auto slots = floatArgSlots(info.argTys, info.nkeys);
  if (slots.empty()) return;

  const CellRef frozenVc = reg(), minCh = reg(), flag = reg(),
                prevTuple = reg(), v0 = reg(), v1 = reg(), diff = reg();
  const CellRef done = newLabel(), unfreeze = newLabel();

  branchIfZero(stream, done);
  mov(S(a0_), S(stream));
  movC(a1_, cStr(std::string(kStreamFrozen)));
  callLabel(rtFind_);
  mov(S(frozenVc), S(r0_));
  branchIfZero(frozenVc, done);
  emit(OpcodeKind::Eq, "", {D(frozenVc), S(true_)}, {flag});
  requireTrue(flag, done);

  mov(S(a0_), S(ingest));
  movC(a1_, cStr(std::string(kIngestFreezeMinChange)));
  callLabel(rtFind_);
  mov(S(minCh), S(r0_));
  branchIfZero(minCh, done);

  mov(S(a0_), S(prev));
  movC(a1_, cStr(std::string(kObsTuple)));
  callLabel(rtFind_);
  mov(S(prevTuple), S(r0_));
  branchIfZero(prevTuple, done);

  for (const auto slot : slots) {
    const CellRef nextSlot = newLabel();
    const auto slotStr     = std::to_string(slot);
    mov(S(a0_), S(prevTuple));
    movC(a1_, cStr(slotStr));
    callLabel(rtFind_);
    mov(S(v0), S(r0_));
    branchIfZero(v0, nextSlot);
    mov(S(a0_), S(newTuple));
    movC(a1_, cStr(slotStr));
    callLabel(rtFind_);
    mov(S(v1), S(r0_));
    branchIfZero(v1, nextSlot);
    emit(OpcodeKind::Sub, "", {D(v1), D(v0)}, {diff});
    emit(OpcodeKind::Abs, "", {S(diff)}, {diff});
    emit(OpcodeKind::Gte, "", {S(diff), D(minCh)}, {flag});
    branch(S(flag), unfreeze);
    place(nextSlot);
  }
  jump(done);

  place(unfreeze);
  // I4-1b: clearing `frozen` on movement changes liveness flags; bump the
  // epistemic-state version here.
  mov(D(frozenVc), S(false_));
  callClearField(stream, std::string(kStreamFrozenUntil));
  place(done);
}

/// a0 = `$turn.ingest`, a1 = halfLife (value), a2 = suspect (value),
/// a3 = minEvents (value). r0 = true if an inactive profile was pruned, false
/// if no eligible candidate exists (design 5.6).
void Gen::emitRtPruneProfile() {
  beginInternal(*rtPruneProfile_);
  const auto &vars   = core_.dims().vars;
  const auto &values = core_.dims().values;
  const auto &clone  = core_.dims().clone;

  const CellRef ingest = reg(), halfLife = reg(), suspect = reg(),
                minEvents = reg(), boundRec = reg();
  const CellRef p = reg(), vc = reg(), flag = reg(), lr = reg(),
                bestProf = reg(), bestHasLr = reg(), bestLr = reg();
  const CellRef loop = newLabel(), doneWalk = newLabel(), nextProf = newLabel(),
                take = newLabel(), tieBreak = newLabel();

  mov(S(ingest), S(a0_));
  mov(S(halfLife), S(a1_));
  mov(S(suspect), S(a2_));
  mov(S(minEvents), S(a3_));

  const auto find = [&](CellRef record, std::string_view name, CellRef out) {
    mov(S(a0_), S(record));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };
  const auto holdsTrue = [&](CellRef cell, CellRef out) {
    const CellRef no = newLabel();
    movC(out, false_);
    branchIfZero(cell, no);
    emit(OpcodeKind::Eq, "", {D(cell), S(true_)}, {out});
    place(no);
  };

  find(ingest, kIngestBound, boundRec);
  movC(bestProf, zero_);
  movC(bestHasLr, false_);
  movC(bestLr, zero_);

  mov(S(p), S(rd(S(agentCell_), dims_.trust)));
  place(loop);
  branchIfZero(p, doneWalk);

  // 1. Live (not already retired).
  find(p, kProfileRetired, vc);
  holdsTrue(vc, flag);
  branch(S(flag), nextProf);

  // 2. Not in `$turn.ingest.bound`.
  {
    const CellRef bf = reg(), bLoop = newLabel(), bDone = newLabel();
    branchIfZero(boundRec, bDone);
    mov(S(bf), S(rd(D(boundRec), vars)));
    branchIfZero(bf, bDone);
    place(bLoop);
    mov(S(bf), S(rd(D(bf), vars)));
    branchIfZero(bf, bDone);
    textEq(D(bf), D(p), flag);
    branch(S(flag), nextProf);
    jump(bLoop);
    place(bDone);
  }

  // 3. Silent or never heard (`last_receive` absent).
  find(p, kProfileLastReceive, lr);
  {
    const CellRef neverHeard = newLabel();
    branchIfZero(lr, neverHeard);
    find(p, kProfileSilent, vc);
    holdsTrue(vc, flag);
    requireTrue(flag, nextProf);
    place(neverHeard);
  }

  // 4. NOMINAL and not latched (derived authoritatively through `rtHealth_`).
  callHealth(p, halfLife, suspect, minEvents, false_);
  emit(OpcodeKind::Eq, "", {S(r0_), S(cStr(std::string(kObsHealthNominal)))},
       {flag});
  requireTrue(flag, nextProf);

  // 5. Holds no `pinned == true` record.
  {
    const CellRef v = reg(), rName = reg(), rRec = reg(), pin = reg();
    const CellRef cLoop = newLabel(), cDone = newLabel(), cNext = newLabel();
    mov(S(v), S(rd(D(p), clone)));
    place(cLoop);
    branchIfZero(v, cDone);
    mov(S(rName), S(rd(D(v), values, true)));
    branchIfZero(rName, cNext);
    headOf(rName, vars, rRec);
    find(rRec, kObsPinned, pin);
    holdsTrue(pin, flag);
    branch(S(flag), nextProf);
    place(cNext);
    mov(S(v), S(rd(D(v), clone)));
    jump(cLoop);
    place(cDone);
  }

  // 5b. A24 pruning guard (`m12`, `i4-d2-design.md` §3.3): refuse any profile
  //     with learned evidence (non-zero gate counters, `label_count > 0`, or
  //     non-prior `alpha`/`beta`).
  for (const auto gate : {kProfileGateEventsFast, kProfileGateEventsSlow}) {
    const CellRef g = reg(), noGate = newLabel();
    find(p, gate, g);
    branchIfZero(g, noGate);
    emit(OpcodeKind::Gt, "gev>0?", {D(g), S(cFloat(0.0))}, {flag});
    branch(S(flag), nextProf);
    place(noGate);
  }
  {
    const CellRef cal = reg(), fv = reg(), pv = reg(), master = reg(),
                  pa = reg(), pb = reg(), eq = reg();
    const CellRef calLoop = newLabel(), calNext = newLabel(),
                  calDone = newLabel(), chkGate = newLabel(),
                  chkPrior = newLabel(), chkBeta = newLabel();
    mov(S(cal), S(rd(D(p), dims_.epistemic)));
    place(calLoop);
    branchIfZero(cal, calDone);
    emit(OpcodeKind::Eq, "cal?",
         {D(cal), S(cStr(std::string(kCalibRecordName)))}, {eq});
    requireTrue(eq, calNext);

    find(cal, kCalibLabelCount, fv);
    branchIfZero(fv, chkGate);
    emit(OpcodeKind::Gt, "lc>0?", {D(fv), S(zero_)}, {flag});
    branch(S(flag), nextProf);

    place(chkGate);
    find(cal, kCalibGateEvents, fv);
    branchIfZero(fv, chkPrior);
    emit(OpcodeKind::Gt, "cgev>0?", {D(fv), S(cFloat(0.0))}, {flag});
    branch(S(flag), nextProf);

    place(chkPrior);
    find(cal, kCalibPolicyView, pv);
    branchIfZero(pv, calNext);
    headOf(pv, clone, master);
    find(master, "prior_alpha", pa);
    branchIfZero(pa, chkBeta);
    find(cal, kCalibAlpha, fv);
    branchIfZero(fv, chkBeta);
    emit(OpcodeKind::Neq, "a!=pa?", {D(fv), D(pa)}, {flag});
    branch(S(flag), nextProf);

    place(chkBeta);
    find(master, "prior_beta", pb);
    branchIfZero(pb, calNext);
    find(cal, kCalibBeta, fv);
    branchIfZero(fv, calNext);
    emit(OpcodeKind::Neq, "b!=pb?", {D(fv), D(pb)}, {flag});
    branch(S(flag), nextProf);

    place(calNext);
    mov(S(cal), S(rd(D(cal), dims_.epistemic)));
    jump(calLoop);
    place(calDone);
  }

  // 6. Pick oldest `last_receive`; never-heard beats heard; ties broken by
  //    lexicographical principal text (normalizing both cells with Value).
  branchIfZero(bestProf, take);
  {
    const CellRef pHeard = newLabel();
    branch(S(lr), pHeard);
    branch(S(bestHasLr), take);
    jump(tieBreak);
    place(pHeard);
    requireTrue(bestHasLr, nextProf);
    emit(OpcodeKind::Lt, "", {D(lr), D(bestLr)}, {flag});
    branch(S(flag), take);
    emit(OpcodeKind::Gt, "", {D(lr), D(bestLr)}, {flag});
    branch(S(flag), nextProf);
  }
  place(tieBreak);
  {
    const CellRef pTxt = reg(), bTxt = reg();
    emitRawRef(OpcodeKind::Value, "", {D(p), S(zero_), S(negOne_)}, pTxt);
    emitRawRef(OpcodeKind::Value, "", {D(bestProf), S(zero_), S(negOne_)},
               bTxt);
    emit(OpcodeKind::Lt, "", {D(pTxt), D(bTxt)}, {flag});
    requireTrue(flag, nextProf);
  }
  place(take);
  mov(S(bestProf), S(p));
  mov(S(bestLr), S(lr));
  {
    const CellRef noLr = newLabel(), setDone = newLabel();
    branchIfZero(lr, noLr);
    movC(bestHasLr, true_);
    jump(setDone);
    place(noLr);
    movC(bestHasLr, false_);
    place(setDone);
  }

  place(nextProf);
  mov(S(p), S(rd(D(p), dims_.trust)));
  jump(loop);

  place(doneWalk);
  {
    const CellRef haveVictim = newLabel();
    branch(S(bestProf), haveVictim);
    movC(r0_, false_);
    ret();
    place(haveVictim);
  }

  // Retire the victim in place, keeping its tombstone and incarnation floor.
  // I4-1b: pruning withdraws supports; bump the epistemic-state version here.
  mov(S(a0_), S(bestProf));
  loadRef(a1_, cInt(std::numeric_limits<std::int64_t>::max()));
  loadRef(a2_, zero_);
  movC(a3_, cStr(std::string(kRetiredByRetire)));
  callLabel(rtSourceDrop_);
  callClearField(bestProf, std::string(kProfileDedup));
  callClearField(bestProf, std::string(kProfileStreams));
  putScalar(bestProf, kProfileRetired, S(true_));

  const CellRef vTxt = reg(), vInc = reg();
  const CellRef doneInc = newLabel();
  emitRawRef(OpcodeKind::Value, "", {D(bestProf), S(zero_), S(negOne_)}, vTxt);
  putScalar(ingest, kIngestPruned, D(vTxt));
  find(bestProf, kProfileIncarnation, vInc);
  branchIfZero(vInc, doneInc);
  putScalar(ingest, kIngestPrunedIncarnation, D(vInc));
  place(doneInc);
  movC(r0_, true_);
  ret();
}

} // namespace xanadu::vagent::runtime::codegen
