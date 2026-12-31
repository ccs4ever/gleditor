/**
 * @file epistemic_emit_ledger.cpp
 * @brief Emitters for the label ledger (`I5-1a`, `i4-d2-design.md` §5):
 *        `rtLedgerRecompute_` (Neumaier compensated full recompute from
 *        `prior` in ascending `ordinal` order) and `ledgerEntry`
 *        (`ledgerApply`: `ML-3` in-place replacement splicing, `ML-4`/`m8`
 *        epoch/rebase/horizon gates, `ML-5` `frozen` gate, `P2-5` caps).
 */
#include <limits>
#include <string>

#include "common/xanadu/vagent/runtime/compiler_gen.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_calibration.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_clock.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_shape.hpp"

namespace xanadu::vagent::runtime::codegen {

void Gen::emitRtLedgerRecompute() {
  beginInternal(*rtLedgerRecompute_);
  const CellRef calib = reg(), pa = reg(), pb = reg();
  mov(S(calib), S(a0_));
  mov(S(pa), S(a1_));
  mov(S(pb), S(a2_));

  const auto find = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };

  const CellRef ledger = reg(), e = reg(), vcY = reg(), vcQ = reg(), q = reg(),
                sPos = reg(), cPos = reg(), sNeg = reg(), cNeg = reg(),
                t = reg(), absS = reg(), absX = reg(), ge = reg(), d1 = reg(),
                d2 = reg(), isOne = reg(), isZero = reg(), alpha = reg(),
                beta = reg();
  const CellRef loop = newLabel(), done = newLabel(), negBranch = newLabel(),
                posElse = newLabel(), posDone = newLabel(),
                negElse = newLabel(), negDone = newLabel(),
                nextElem = newLabel();

  movC(sPos, cFloat(0.0));
  movC(cPos, cFloat(0.0));
  movC(sNeg, cFloat(0.0));
  movC(cNeg, cFloat(0.0));

  find(calib, kCalibLedger, ledger);
  branchIfZero(ledger, done);
  mov(S(e), S(rd(D(ledger), core_.dims().grab)));

  place(loop);
  branchIfZero(e, done);
  find(e, kLedgerY, vcY);
  branchIfZero(vcY, nextElem);
  find(e, kLedgerQ, vcQ);
  branchIfZero(vcQ, nextElem);
  emit(OpcodeKind::Add, "q", {D(vcQ), S(cFloat(0.0))}, {q});
  emit(OpcodeKind::Eq, "y==1?", {D(vcY), S(one_)}, {isOne});
  requireTrue(isOne, negBranch);

  // Neumaier compensated accumulation onto (sPos, cPos) (`I4-D1` §3.5).
  emit(OpcodeKind::Add, "t+", {S(sPos), S(q)}, {t});
  emit(OpcodeKind::Abs, "|s+|", {S(sPos)}, {absS});
  emit(OpcodeKind::Abs, "|x+|", {S(q)}, {absX});
  emit(OpcodeKind::Gte, "ge+", {S(absS), S(absX)}, {ge});
  requireTrue(ge, posElse);
  emit(OpcodeKind::Sub, "s-t", {S(sPos), S(t)}, {d1});
  emit(OpcodeKind::Add, "+x", {S(d1), S(q)}, {d2});
  emit(OpcodeKind::Add, "c+", {S(cPos), S(d2)}, {cPos});
  jump(posDone);
  place(posElse);
  emit(OpcodeKind::Sub, "x-t", {S(q), S(t)}, {d1});
  emit(OpcodeKind::Add, "+s", {S(d1), S(sPos)}, {d2});
  emit(OpcodeKind::Add, "c+", {S(cPos), S(d2)}, {cPos});
  place(posDone);
  mov(S(sPos), S(t));
  jump(nextElem);

  place(negBranch);
  emit(OpcodeKind::Eq, "y==0?", {D(vcY), S(zero_)}, {isZero});
  requireTrue(isZero, nextElem);
  emit(OpcodeKind::Add, "t-", {S(sNeg), S(q)}, {t});
  emit(OpcodeKind::Abs, "|s-|", {S(sNeg)}, {absS});
  emit(OpcodeKind::Abs, "|x-|", {S(q)}, {absX});
  emit(OpcodeKind::Gte, "ge-", {S(absS), S(absX)}, {ge});
  requireTrue(ge, negElse);
  emit(OpcodeKind::Sub, "s-t", {S(sNeg), S(t)}, {d1});
  emit(OpcodeKind::Add, "+x", {S(d1), S(q)}, {d2});
  emit(OpcodeKind::Add, "c-", {S(cNeg), S(d2)}, {cNeg});
  jump(negDone);
  place(negElse);
  emit(OpcodeKind::Sub, "x-t", {S(q), S(t)}, {d1});
  emit(OpcodeKind::Add, "+s", {S(d1), S(sNeg)}, {d2});
  emit(OpcodeKind::Add, "c-", {S(cNeg), S(d2)}, {cNeg});
  place(negDone);
  mov(S(sNeg), S(t));

  place(nextElem);
  mov(S(e), S(rd(D(e), core_.dims().step)));
  jump(loop);

  place(done);
  emit(OpcodeKind::Add, "sum+", {S(sPos), S(cPos)}, {d1});
  emit(OpcodeKind::Add, "alpha", {D(pa), S(d1)}, {alpha});
  putScalar(calib, kCalibAlpha, S(alpha));
  emit(OpcodeKind::Add, "sum-", {S(sNeg), S(cNeg)}, {d2});
  emit(OpcodeKind::Add, "beta", {D(pb), S(d2)}, {beta});
  putScalar(calib, kCalibBeta, S(beta));
  ret();
}

void Gen::callLedgerRecompute(CellRef calib, CellRef priorAlpha,
                              CellRef priorBeta) {
  mov(S(a0_), S(calib));
  mov(S(a1_), S(priorAlpha));
  mov(S(a2_), S(priorBeta));
  callLabel(routineLabel(rtLedgerRecompute_, &Gen::emitRtLedgerRecompute));
}

void Gen::emitLedgerEntry(CellRef entryLabel) {
  tail_  = std::nullopt;
  frame_ = nullptr;
  place(entryLabel);

  const FieldInfo &turn = fields_.at(std::string(kFieldTurn));
  const CellRef tp = reg(), lr = reg();
  const CellRef malformed = newLabel(), invalidState = newLabel(),
                noProfile = newLabel(), expired = newLabel(),
                frozenObs = newLabel(), conflict = newLabel(),
                budget = newLabel();

  const auto find = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };

  mov(S(tp), S(rd(S(turn.nameCell), core_.dims().values)));
  find(tp, kTurnLedger, lr);
  branchIfZero(lr, malformed);

  const CellRef vcSource = reg(), vcPred = reg(), vcDom = reg(),
                vcTargetObs = reg(), vcEffId = reg(), vcY = reg(), vcQ = reg(),
                vcEvRef = reg(), vcIssuer = reg(), vcInc = reg(), vcSeq = reg(),
                vcAct = reg(), vcWall = reg(), vcGrant = reg(), vcCap = reg(),
                vcGCap = reg(), vcNowSteady = reg(), vcDriftPpm = reg(),
                vcPredId = reg(), vcFeats = reg(), vcNowWall = reg();

  for (const auto &[fname, out] :
       {std::pair{kLedgerTurnSource, vcSource},
        std::pair{kLedgerTurnPredicate, vcPred},
        std::pair{kLedgerTurnDomain, vcDom},
        std::pair{kLedgerTurnTargetObsId, vcTargetObs},
        std::pair{kLedgerTurnEffectiveId, vcEffId},
        std::pair{kLedgerTurnY, vcY}, std::pair{kLedgerTurnQ, vcQ},
        std::pair{kLedgerTurnEvidenceRef, vcEvRef},
        std::pair{kLedgerTurnIssuer, vcIssuer},
        std::pair{kLedgerTurnIncarnation, vcInc},
        std::pair{kLedgerTurnSequence, vcSeq},
        std::pair{kLedgerTurnAction, vcAct}, std::pair{kLedgerTurnWall, vcWall},
        std::pair{kLedgerTurnGrantId, vcGrant},
        std::pair{kLedgerTurnCap, vcCap},
        std::pair{kLedgerTurnGlobalCap, vcGCap},
        std::pair{kLedgerTurnNowSteady, vcNowSteady},
        std::pair{kLedgerTurnDriftPpm, vcDriftPpm}}) {
    find(lr, fname, out);
    branchIfZero(out, malformed);
  }
  find(lr, kLedgerTurnPredecessor, vcPredId);
  find(lr, kLedgerTurnFeatures, vcFeats);
  find(lr, kLedgerTurnNowWall, vcNowWall);

  // Step 1a: Reject empty required identifiers and domain-check y in {0, 1},
  // q finite in (0, 1], and finite features (`ML-4`).
  for (const auto reqText : {vcTargetObs, vcEffId, vcEvRef}) {
    const CellRef isEmpty = reg();
    textEq(D(reqText), S(cStr("")), isEmpty);
    branch(S(isEmpty), invalidState);
  }
  {
    const CellRef isZ = reg(), isO = reg(), yOk = reg(), qVal = reg(),
                  qGt = reg(), qLe = reg(), qOk = reg();
    emit(OpcodeKind::Eq, "y==0?", {D(vcY), S(zero_)}, {isZ});
    emit(OpcodeKind::Eq, "y==1?", {D(vcY), S(one_)}, {isO});
    emit(OpcodeKind::Or, "yOk?", {S(isZ), S(isO)}, {yOk});
    requireTrue(yOk, invalidState);

    emit(OpcodeKind::Add, "q", {D(vcQ), S(cFloat(0.0))}, {qVal});
    emit(OpcodeKind::Gt, "q>0?", {S(qVal), S(cFloat(0.0))}, {qGt});
    emit(OpcodeKind::Lte, "q<=1?", {S(qVal), S(cFloat(1.0))}, {qLe});
    emit(OpcodeKind::And, "qOk?", {S(qGt), S(qLe)}, {qOk});
    requireTrue(qOk, invalidState);
  }
  const CellRef featCount = reg();
  movC(featCount, zero_);
  {
    const CellRef noFeats = newLabel(), fLoop = newLabel(), fDone = newLabel();
    branchIfZero(vcFeats, noFeats);
    const CellRef fe = reg(), fv = reg(), fHi = reg(), fLo = reg(), fOk = reg();
    mov(S(fe), S(rd(D(vcFeats), core_.dims().grab)));
    place(fLoop);
    branchIfZero(fe, fDone);
    emit(OpcodeKind::Add, "fv", {D(fe), S(cFloat(0.0))}, {fv});
    emit(OpcodeKind::Lte, "f<=max",
         {S(fv), S(cFloat(std::numeric_limits<double>::max()))}, {fHi});
    emit(OpcodeKind::Gte, "f>=min",
         {S(fv), S(cFloat(-std::numeric_limits<double>::max()))}, {fLo});
    emit(OpcodeKind::And, "fOk?", {S(fHi), S(fLo)}, {fOk});
    requireTrue(fOk, invalidState);
    emit(OpcodeKind::Add, "fc+", {S(featCount), S(one_)}, {featCount});
    mov(S(fe), S(rd(D(fe), core_.dims().step)));
    jump(fLoop);
    place(fDone);
    place(noFeats);
  }

  // Locate source profile, target observation, CalibrationRecord, and policy.
  const CellRef prof = reg(), obs = reg();
  callProfileFind(vcSource, prof);
  branchIfZero(prof, noProfile);

  {
    const CellRef v = reg(), name = reg(), rec = reg(), f = reg(), eq = reg();
    const CellRef walk = newLabel(), nextClone = newLabel(),
                  obsFound = newLabel();
    mov(S(v), S(rd(D(prof), core_.dims().clone)));
    place(walk);
    branchIfZero(v, expired);
    mov(S(name), S(rd(D(v), core_.dims().values, true)));
    branchIfZero(name, nextClone);
    headOf(name, core_.dims().vars, rec);
    find(rec, kObsEventId, f);
    branchIfZero(f, nextClone);
    textEq(D(f), D(vcTargetObs), eq);
    requireTrue(eq, nextClone);
    find(rec, kObsPredicate, f);
    branchIfZero(f, nextClone);
    textEq(D(f), D(vcPred), eq);
    requireTrue(eq, nextClone);
    find(rec, kObsDomain, f);
    branchIfZero(f, nextClone);
    textEq(D(f), D(vcDom), eq);
    requireTrue(eq, nextClone);
    mov(S(obs), S(rec));
    jump(obsFound);
    place(nextClone);
    mov(S(v), S(rd(D(v), core_.dims().clone)));
    jump(walk);
    place(obsFound);
  }

  // Step 1b: Reset / epoch / schema gates (`ML-4`).
  {
    const CellRef vcRetBy = reg(), isRst = reg(), notRst = newLabel();
    find(obs, kObsRetiredBy, vcRetBy);
    branchIfZero(vcRetBy, notRst);
    textEq(D(vcRetBy), S(cStr(std::string(kRetiredByReset))), isRst);
    branch(S(isRst), expired);
    place(notRst);
  }

  const CellRef calib = reg();
  callCalibFind(prof, obs, zero_, calib);
  branchIfZero(calib, expired);

  const CellRef calEp = reg(), modEp = reg(), featSch = reg(), obsVer = reg();
  find(calib, kCalibCalibrationEpoch, calEp);
  find(calib, kCalibModelEpoch, modEp);
  find(calib, kCalibFeatureSchema, featSch);
  branchIfZero(calEp, invalidState);
  branchIfZero(modEp, invalidState);
  branchIfZero(featSch, invalidState);
  {
    const CellRef vcProfEp = reg(), profEp = reg(), eq = reg(),
                  haveProfEp = newLabel(), checkedProfEp = newLabel();
    find(prof, kProfileResetEpoch, vcProfEp);
    branchIfZero(vcProfEp, haveProfEp);
    mov(S(profEp), D(vcProfEp));
    jump(checkedProfEp);
    place(haveProfEp);
    movC(profEp, zero_);
    place(checkedProfEp);
    emit(OpcodeKind::Eq, "ce==re?", {D(calEp), S(profEp)}, {eq});
    requireTrue(eq, expired);
  }
  for (const auto &[obsF, calV] : {std::pair{kObsCalibrationEpoch, calEp},
                                   std::pair{kObsModelEpoch, modEp},
                                   std::pair{kObsFeatureSchema, featSch}}) {
    const CellRef f = reg(), eq = reg();
    find(obs, obsF, f);
    branchIfZero(f, expired);
    emit(OpcodeKind::Eq, "ep?", {D(f), D(calV)}, {eq});
    requireTrue(eq, expired);
  }
  find(obs, kObsVersion, obsVer);
  branchIfZero(obsVer, invalidState);

  const CellRef pv = reg(), master = reg(), pa = reg(), pb = reg(),
                vcClock = reg(), vcHorizon = reg();
  find(calib, kCalibPolicyView, pv);
  branchIfZero(pv, invalidState);
  headOf(pv, core_.dims().clone, master);
  branchIfZero(master, invalidState);
  find(master, "prior_alpha", pa);
  find(master, "prior_beta", pb);
  find(master, "clock", vcClock);
  find(master, "feedback_horizon", vcHorizon);
  for (const auto reqF : {pa, pb, vcClock, vcHorizon})
    branchIfZero(reqF, invalidState);

  // Step 1c: `m8` clock rebase & `feedback_horizon` check (`ML-4`).
  {
    const CellRef vcAcq = reg(), vcUnc = reg(), isMapped = reg(), age = reg(),
                  horS = reg(), lim = reg(), tooOld = reg();
    const CellRef wallBranch = newLabel(), horizonDone = newLabel();
    find(obs, kObsAcquiredAt, vcAcq);
    find(obs, kObsAcquiredUncertainty, vcUnc);
    branchIfZero(vcAcq, invalidState);
    branchIfZero(vcUnc, invalidState);
    textEq(D(vcClock), S(cStr("actor_mapped")), isMapped);
    requireTrue(isMapped, wallBranch);

    const CellRef vcObsInst = reg(), rbOk = reg(), rebasedAcq = reg(),
                  totUnc = reg();
    find(obs, kObsClockInstance, vcObsInst);
    branchIfZero(vcObsInst, expired);
    mov(S(a0_), S(vcObsInst));
    mov(S(a1_), S(vcAcq));
    mov(S(a2_), S(vcNowSteady));
    mov(S(a3_), S(vcDriftPpm));
    callLabel(rtClockRebase_);
    emit(OpcodeKind::Eq, "rbok?", {S(r0_), S(cInt(kRebaseOk))}, {rbOk});
    requireTrue(rbOk, expired);
    emit(OpcodeKind::Add, "reacq", {D(vcAcq), S(r1_)}, {rebasedAcq});
    emit(OpcodeKind::Add, "unc", {D(vcUnc), S(a2_)}, {totUnc});
    emit(OpcodeKind::Sub, "age", {D(vcNowSteady), S(rebasedAcq)}, {age});
    emit(OpcodeKind::Mul, "hms", {D(vcHorizon), S(cFloat(0.001))}, {horS});
    emit(OpcodeKind::Add, "lim", {S(horS), S(totUnc)}, {lim});
    emit(OpcodeKind::Gt, "exp?", {S(age), S(lim)}, {tooOld});
    branch(S(tooOld), expired);
    jump(horizonDone);

    place(wallBranch);
    branchIfZero(vcNowWall, expired);
    emit(OpcodeKind::Sub, "age", {D(vcNowWall), D(vcAcq)}, {age});
    emit(OpcodeKind::Mul, "hms", {D(vcHorizon), S(cFloat(0.001))}, {horS});
    emit(OpcodeKind::Add, "lim", {S(horS), D(vcUnc)}, {lim});
    emit(OpcodeKind::Gt, "exp?", {S(age), S(lim)}, {tooOld});
    branch(S(tooOld), expired);
    place(horizonDone);
  }

  // Step 1d: `ML-5` frozen check.
  {
    const CellRef vcFrz = reg(), isFrz = reg(), notFrz = newLabel();
    find(obs, kObsFrozen, vcFrz);
    branchIfZero(vcFrz, notFrz);
    emit(OpcodeKind::Eq, "frz?", {D(vcFrz), S(true_)}, {isFrz});
    branch(S(isFrz), frozenObs);
    place(notFrz);
  }

  // Step 2: Uniqueness, `P2-5` caps, `VerificationVersion` stub, and append or
  // `ML-3` in-place replacement splice.
  const CellRef ledgerHead = reg(), vcLblCnt = reg(), vcNxtOrd = reg(),
                vcLedCls = reg();
  find(calib, kCalibLedger, ledgerHead);
  find(calib, kCalibLabelCount, vcLblCnt);
  find(calib, kCalibNextOrdinal, vcNxtOrd);
  find(calib, kCalibLedgerCells, vcLedCls);
  for (const auto reqC : {ledgerHead, vcLblCnt, vcNxtOrd, vcLedCls})
    branchIfZero(reqC, invalidState);

  // Locate EpistemicLedgerCounter on `agent + d.epistemic` (absent -> 0).
  const CellRef counterRec = reg(), vcCounterEnt = reg(), curGlobalEnt = reg();
  {
    const CellRef ac = reg(), isLc = reg(), scan = newLabel(),
                  nextA = newLabel(), absent = newLabel(), found = newLabel();
    movC(counterRec, zero_);
    movC(vcCounterEnt, zero_);
    movC(curGlobalEnt, zero_);
    mov(S(ac), S(rd(S(agentCell_), dims_.epistemic)));
    place(scan);
    branchIfZero(ac, absent);
    emit(OpcodeKind::Eq, "lcnt?",
         {D(ac), S(cStr(std::string(kLedgerCounterRecordName)))}, {isLc});
    requireTrue(isLc, nextA);
    mov(S(counterRec), S(ac));
    find(ac, kLedgerCounterField, vcCounterEnt);
    branchIfZero(vcCounterEnt, absent);
    mov(S(curGlobalEnt), D(vcCounterEnt));
    jump(found);
    place(nextA);
    mov(S(ac), S(rd(D(ac), dims_.epistemic)));
    jump(scan);
    place(absent);
    place(found);
  }

  const auto mintVerVer = [&]() {
    const CellRef vv = reg();
    alloc(vv);
    mov(D(vv), S(cStr(std::string(kVerVerRecordName))));
    const auto setVal = [&](std::string_view fname, Opd val) {
      CellRef vc;
      callSetField(vv, std::string(fname), std::nullopt, vc);
      mov(D(vc), val);
    };
    setVal(kVerVerEvidenceRef, D(vcEvRef));
    setVal(kVerVerIssuer, D(vcIssuer));
    setVal(kVerVerIncarnation, D(vcInc));
    setVal(kVerVerSequence, D(vcSeq));
    setVal(kVerVerAction, D(vcAct));
    setVal(kVerVerWall, D(vcWall));
    setVal(kVerVerGrantId, D(vcGrant));
    emitAppendTail(S(agentCell_), dims_.epistemic, dims_.epistemic, vv);
  };

  const auto mintLedgerEntry = [&](Opd ordVal, bool withPredecessor,
                                   CellRef outEntry, CellRef outCells) {
    alloc(outEntry);
    mov(D(outEntry), S(cStr(std::string(kLedgerEntryRecordName))));
    const auto setVal = [&](std::string_view fname, Opd val) {
      CellRef vc;
      callSetField(outEntry, std::string(fname), std::nullopt, vc);
      mov(D(vc), val);
    };
    setVal(kLedgerTargetObsId, D(vcTargetObs));
    setVal(kLedgerTargetVersion, D(obsVer));
    setVal(kLedgerCalibrationEpoch, D(calEp));
    setVal(kLedgerModelEpoch, D(modEp));
    setVal(kLedgerFeatureSchema, D(featSch));
    setVal(kLedgerEffectiveId, D(vcEffId));
    setVal(kLedgerY, D(vcY));
    setVal(kLedgerQ, D(vcQ));
    setVal(kLedgerOrdinal, ordVal);
    setVal(kLedgerEvidenceRef, D(vcEvRef));
    movC(outCells, cInt(kLedgerBaseCells));
    if (withPredecessor) {
      setVal(kLedgerPredecessor, D(vcPredId));
      emit(OpcodeKind::Add, "cls+2", {S(outCells), S(cInt(2))}, {outCells});
    }
    const CellRef noF = newLabel(), fCopy = newLabel(), fCopied = newLabel();
    branchIfZero(vcFeats, noF);
    const CellRef fl = reg(), fe = reg(), elem = reg(), tmp = reg();
    CellRef vcF;
    alloc(fl);
    mov(D(fl), S(cStr(std::string(kListContent))));
    mov(S(fe), S(rd(D(vcFeats), core_.dims().grab)));
    place(fCopy);
    branchIfZero(fe, fCopied);
    alloc(elem);
    mov(D(elem), D(fe));
    callListPush(fl, elem);
    mov(S(fe), S(rd(D(fe), core_.dims().step)));
    jump(fCopy);
    place(fCopied);
    callSetField(outEntry, std::string(kLedgerFeatures), fl, vcF);
    emit(OpcodeKind::Add, "cls+2", {S(outCells), S(cInt(2))}, {tmp});
    emit(OpcodeKind::Add, "cls+f", {S(tmp), S(featCount)}, {outCells});
    place(noF);
  };

  const CellRef doAppend = newLabel(), updateObs = newLabel();
  branchIfZero(vcPredId, doAppend);

  // Replacement path (`ML-3`, exempt from `ledger_cap` and
  // `ledger_global_cap`).
  {
    const CellRef oldEntry = reg(), cur = reg(), f = reg(), eq = reg(),
                  oldOrd = reg(), oldCells = reg(), newEntry = reg(),
                  newCells = reg(), prevE = reg(), nxtE = reg();
    const CellRef scan = newLabel(), nextE = newLabel(), scanDone = newLabel(),
                  spliceHead = newLabel(), spliceTail = newLabel(),
                  spliceDone = newLabel();

    textEq(D(vcEffId), D(vcPredId), eq);
    branch(S(eq), conflict);

    movC(oldEntry, zero_);
    mov(S(cur), S(rd(D(ledgerHead), core_.dims().grab)));
    place(scan);
    branchIfZero(cur, scanDone);
    find(cur, kLedgerEffectiveId, f);
    branchIfZero(f, nextE);
    textEq(D(f), D(vcEffId), eq);
    branch(S(eq), conflict);
    textEq(D(f), D(vcPredId), eq);
    requireTrue(eq, nextE);
    find(cur, kLedgerTargetObsId, f);
    branchIfZero(f, nextE);
    textEq(D(f), D(vcTargetObs), eq);
    requireTrue(eq, nextE);
    mov(S(oldEntry), S(cur));
    place(nextE);
    mov(S(cur), S(rd(D(cur), core_.dims().step)));
    jump(scan);

    place(scanDone);
    branchIfZero(oldEntry, conflict);
    find(oldEntry, kLedgerOrdinal, oldOrd);
    branchIfZero(oldOrd, invalidState);

    movC(oldCells, cInt(kLedgerBaseCells));
    {
      const CellRef op = reg(), of = reg(), fc = reg(), tmp = reg(),
                    noOp = newLabel(), noOf = newLabel();
      find(oldEntry, kLedgerPredecessor, op);
      branchIfZero(op, noOp);
      emit(OpcodeKind::Add, "oc+2", {S(oldCells), S(cInt(2))}, {oldCells});
      place(noOp);
      find(oldEntry, kLedgerFeatures, of);
      branchIfZero(of, noOf);
      callListCount(of, fc);
      emit(OpcodeKind::Add, "oc+2", {S(oldCells), S(cInt(2))}, {tmp});
      emit(OpcodeKind::Add, "oc+f", {S(tmp), S(fc)}, {oldCells});
      place(noOf);
    }

    mintVerVer();
    mintLedgerEntry(D(oldOrd), true, newEntry, newCells);

    // Splice `newEntry` in place of `oldEntry` keeping strict ordinal order.
    mov(S(prevE), S(rd(D(oldEntry), core_.dims().step, true)));
    mov(S(nxtE), S(rd(D(oldEntry), core_.dims().step)));
    branchIfZero(prevE, spliceHead);
    breakOp(D(prevE), core_.dims().step);
    linkOp(D(prevE), core_.dims().step, D(newEntry));
    jump(spliceTail);
    place(spliceHead);
    breakOp(D(ledgerHead), core_.dims().grab);
    linkOp(D(ledgerHead), core_.dims().grab, D(newEntry));
    place(spliceTail);
    branchIfZero(nxtE, spliceDone);
    breakOp(D(oldEntry), core_.dims().step);
    linkOp(D(newEntry), core_.dims().step, D(nxtE));
    place(spliceDone);

    const CellRef diff = reg(), updated = reg();
    emit(OpcodeKind::Sub, "dc", {S(newCells), S(oldCells)}, {diff});
    emit(OpcodeKind::Add, "lc+", {D(vcLedCls), S(diff)}, {updated});
    mov(D(vcLedCls), S(updated));
    jump(updateObs);
  }

  // Append path (`P2-5` per-record and global caps + uniqueness).
  place(doAppend);
  {
    const CellRef over = reg();
    emit(OpcodeKind::Gte, "l>=cap?", {D(vcLblCnt), D(vcCap)}, {over});
    branch(S(over), budget);
    emit(OpcodeKind::Gte, "g>=cap?", {S(curGlobalEnt), D(vcGCap)}, {over});
    branch(S(over), budget);

    const CellRef e = reg(), f = reg(), eq = reg(), scan = newLabel(),
                  checkEff = newLabel(), nextE = newLabel(), okNew = newLabel();
    mov(S(e), S(rd(D(ledgerHead), core_.dims().grab)));
    place(scan);
    branchIfZero(e, okNew);
    find(e, kLedgerTargetObsId, f);
    branchIfZero(f, checkEff);
    textEq(D(f), D(vcTargetObs), eq);
    branch(S(eq), conflict);
    place(checkEff);
    find(e, kLedgerEffectiveId, f);
    branchIfZero(f, nextE);
    textEq(D(f), D(vcEffId), eq);
    branch(S(eq), conflict);
    place(nextE);
    mov(S(e), S(rd(D(e), core_.dims().step)));
    jump(scan);
    place(okNew);

    mintVerVer();
    const CellRef newEntry = reg(), newCells = reg();
    mintLedgerEntry(D(vcNxtOrd), false, newEntry, newCells);
    callListPush(ledgerHead, newEntry);

    const CellRef tmp = reg();
    emit(OpcodeKind::Add, "ord+", {D(vcNxtOrd), S(one_)}, {tmp});
    mov(D(vcNxtOrd), S(tmp));
    emit(OpcodeKind::Add, "cnt+", {D(vcLblCnt), S(one_)}, {tmp});
    mov(D(vcLblCnt), S(tmp));
    emit(OpcodeKind::Add, "cls+", {D(vcLedCls), S(newCells)}, {tmp});
    mov(D(vcLedCls), S(tmp));

    const CellRef haveCtr = newLabel(), ctrDone = newLabel();
    branch(S(vcCounterEnt), haveCtr);
    {
      const CellRef rec = reg();
      CellRef vc;
      alloc(rec);
      mov(D(rec), S(cStr(std::string(kLedgerCounterRecordName))));
      callSetField(rec, std::string(kLedgerCounterField), std::nullopt, vc);
      mov(D(vc), S(one_));
      emitAppendTail(S(agentCell_), dims_.epistemic, dims_.epistemic, rec);
    }
    jump(ctrDone);
    place(haveCtr);
    emit(OpcodeKind::Add, "ent+", {D(vcCounterEnt), S(one_)}, {tmp});
    mov(D(vcCounterEnt), S(tmp));
    place(ctrDone);
  }

  // Update `obs.verdict`, `obs.verdict_epoch`, and `obs.verdict_revisions`.
  place(updateObs);
  {
    const CellRef vcVerdict = reg(), vcVerEp = reg(), vcRevs = reg(),
                  isOne = reg(), rev = reg();
    const CellRef rej = newLabel(), vDone = newLabel(), noRevs = newLabel();
    find(obs, kObsVerdict, vcVerdict);
    branchIfZero(vcVerdict, vDone);
    emit(OpcodeKind::Eq, "y==1?", {D(vcY), S(one_)}, {isOne});
    requireTrue(isOne, rej);
    mov(D(vcVerdict), S(cStr(std::string(kObsVerdictAccepted))));
    jump(vDone);
    place(rej);
    mov(D(vcVerdict), S(cStr(std::string(kObsVerdictRejected))));
    place(vDone);

    find(obs, kObsVerdictEpoch, vcVerEp);
    {
      const CellRef noVe = newLabel();
      branchIfZero(vcVerEp, noVe);
      mov(D(vcVerEp), D(calEp));
      place(noVe);
    }

    find(obs, kObsVerdictRevisions, vcRevs);
    branchIfZero(vcRevs, noRevs);
    alloc(rev);
    mov(D(rev), D(vcEffId));
    callListPush(vcRevs, rev);
    place(noRevs);
  }

  // Step 3 & 4: Full Neumaier recompute of `(alpha, beta)` and version bump.
  callLedgerRecompute(calib, pa, pb);
  callBumpStateVersion();
  endObservation(kTurnResultCommitted);

  place(malformed);
  endObservation(kTurnResultIngestionFault);
  place(invalidState);
  endObservation(kTurnResultInvalidEpistemicState);
  place(noProfile);
  endObservation(kTurnResultNoProfile);
  place(expired);
  endObservation(kTurnResultExpiredLabel);
  place(frozenObs);
  endObservation(kTurnResultFrozenObservation);
  place(conflict);
  endObservation(kTurnResultVerificationConflict);
  place(budget);
  endObservation(kTurnResultEpistemicBudget);
}

} // namespace xanadu::vagent::runtime::codegen
