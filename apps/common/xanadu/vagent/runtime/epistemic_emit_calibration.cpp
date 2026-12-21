/**
 * @file epistemic_emit_calibration.cpp
 * @brief Emitters for `EpistemicStateVersion` bumps, per-source
 *        `CalibrationRecord` lookup/creation, `X-6` retired-chain re-homing,
 *        and `P2-4` `O(1)` reset (`I4-1b`, `i4-d2-design.md` §§3.2, 4, 5.3).
 */
#include <string>

#include "common/xanadu/vagent/runtime/compiler_gen.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_calibration.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_shape.hpp"

namespace xanadu::vagent::runtime::codegen {

void Gen::emitRtBumpStateVersion() {
  beginInternal(*rtBumpStateVersion_);
  if (stateVersionCell_) {
    const CellRef r = reg(), nxt = reg();
    loadRef(r, *stateVersionCell_);
    emit(OpcodeKind::Add, "ver+", {D(r), S(one_)}, {nxt});
    mov(D(r), S(nxt));
  }
  ret();
}

void Gen::callBumpStateVersion() {
  callLabel(routineLabel(rtBumpStateVersion_, &Gen::emitRtBumpStateVersion));
}

void Gen::emitRtCalibFind() {
  beginInternal(*rtCalibFind_);
  const CellRef prof = reg(), obsRec = reg(), keyHash = reg();
  mov(S(prof), S(a0_));
  mov(S(obsRec), S(a1_));
  mov(S(keyHash), S(a2_));

  const CellRef miss = newLabel();
  const auto find    = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };

  const CellRef obsPrincipal = reg(), obsPred = reg(), obsDom = reg(),
                obsCalEp = reg(), obsModEp = reg(), obsFeatSch = reg();
  for (const auto &[name, out] :
       {std::pair{kObsSource, obsPrincipal}, std::pair{kObsPredicate, obsPred},
        std::pair{kObsDomain, obsDom},
        std::pair{kObsCalibrationEpoch, obsCalEp},
        std::pair{kObsModelEpoch, obsModEp},
        std::pair{kObsFeatureSchema, obsFeatSch}}) {
    find(obsRec, name, out);
    branchIfZero(out, miss);
  }

  const CellRef c = reg(), fval = reg(), eq = reg();
  const CellRef loop = newLabel(), nextC = newLabel(), hashDone = newLabel();
  mov(S(c), S(rd(D(prof), dims_.epistemic)));
  place(loop);
  branchIfZero(c, miss);
  emit(OpcodeKind::Eq, "cal?", {D(c), S(cStr(std::string(kCalibRecordName)))},
       {eq});
  requireTrue(eq, nextC);

  branchIfZero(keyHash, hashDone);
  find(c, kCalibKeyHash, fval);
  branchIfZero(fval, hashDone);
  textEq(D(fval), D(keyHash), eq);
  requireTrue(eq, nextC);
  place(hashDone);

  // Key-hash match is an accelerator only; always verify all 6 key fields.
  for (const auto &[cname, want] :
       {std::pair{kCalibPrincipal, obsPrincipal},
        std::pair{kCalibPredicate, obsPred}, std::pair{kCalibDomain, obsDom}}) {
    find(c, cname, fval);
    branchIfZero(fval, nextC);
    textEq(D(fval), D(want), eq);
    requireTrue(eq, nextC);
  }
  for (const auto &[cname, want] :
       {std::pair{kCalibCalibrationEpoch, obsCalEp},
        std::pair{kCalibModelEpoch, obsModEp},
        std::pair{kCalibFeatureSchema, obsFeatSch}}) {
    find(c, cname, fval);
    branchIfZero(fval, nextC);
    emit(OpcodeKind::Eq, "ceq?", {D(fval), D(want)}, {eq});
    requireTrue(eq, nextC);
  }
  mov(S(r0_), S(c));
  ret();

  place(nextC);
  mov(S(c), S(rd(D(c), dims_.epistemic)));
  jump(loop);

  place(miss);
  movC(r0_, zero_);
  ret();
}

void Gen::emitRtCalibEnsure() {
  beginInternal(*rtCalibEnsure_);
  const CellRef prof = reg(), obsRec = reg(), keyHash = reg(), master = reg();
  mov(S(prof), S(a0_));
  mov(S(obsRec), S(a1_));
  mov(S(keyHash), S(a2_));
  mov(S(master), S(a3_));

  mov(S(a0_), S(prof));
  mov(S(a1_), S(obsRec));
  mov(S(a2_), S(keyHash));
  callLabel(routineLabel(rtCalibFind_, &Gen::emitRtCalibFind));
  const CellRef create = newLabel();
  branchIfZero(r0_, create);
  ret();

  place(create);
  const auto find = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };
  const CellRef obsPrincipal = reg(), obsPred = reg(), obsDom = reg(),
                obsCalEp = reg(), obsModEp = reg(), obsFeatSch = reg(),
                priorAlpha = reg(), priorBeta = reg();
  for (const auto &[name, out] :
       {std::pair{kObsSource, obsPrincipal}, std::pair{kObsPredicate, obsPred},
        std::pair{kObsDomain, obsDom},
        std::pair{kObsCalibrationEpoch, obsCalEp},
        std::pair{kObsModelEpoch, obsModEp},
        std::pair{kObsFeatureSchema, obsFeatSch}})
    find(obsRec, name, out);
  find(master, "prior_alpha", priorAlpha);
  find(master, "prior_beta", priorBeta);

  const CellRef c = reg(), pv = reg(), lg = reg(), old = reg();
  const CellRef lone = newLabel(), hasHash = newLabel(), hashSet = newLabel();
  alloc(c);
  mov(D(c), S(cStr(std::string(kCalibRecordName))));

  // Splice `policy_view` clone occurrence posward onto `master + d.clone`.
  alloc(pv);
  mov(D(pv), D(master));
  mov(S(old), S(rd(D(master), core_.dims().clone)));
  breakOp(D(master), core_.dims().clone);
  linkOp(D(master), core_.dims().clone, D(pv));
  branchIfZero(old, lone);
  linkOp(D(pv), core_.dims().clone, D(old));
  place(lone);

  alloc(lg);
  mov(D(lg), S(cStr(std::string(kListContent))));

  const auto setVal = [&](std::string_view fname, Opd val) {
    CellRef vc;
    callSetField(c, std::string(fname), std::nullopt, vc);
    mov(D(vc), val);
  };
  setVal(kCalibPrincipal, D(obsPrincipal));
  setVal(kCalibPredicate, D(obsPred));
  setVal(kCalibDomain, D(obsDom));
  setVal(kCalibCalibrationEpoch, D(obsCalEp));
  setVal(kCalibModelEpoch, D(obsModEp));
  setVal(kCalibFeatureSchema, D(obsFeatSch));
  {
    CellRef vc;
    callSetField(c, std::string(kCalibKeyHash), std::nullopt, vc);
    branch(S(keyHash), hasHash);
    mov(D(vc), S(cStr("")));
    jump(hashSet);
    place(hasHash);
    mov(D(vc), D(keyHash));
    place(hashSet);
  }
  {
    CellRef vc;
    callSetField(c, std::string(kCalibPolicyView), pv, vc);
  }
  setVal(kCalibAlpha, D(priorAlpha));
  setVal(kCalibBeta, D(priorBeta));
  setVal(kCalibLabelCount, S(zero_));
  setVal(kCalibNextOrdinal, S(zero_));
  setVal(kCalibLedgerCells, S(zero_));
  setVal(kCalibCountedCodesVersion, S(cInt(kHealthRefusalCodesVersion)));
  {
    CellRef vc;
    callSetField(c, std::string(kCalibLedger), lg, vc);
  }
  emitAppendTail(D(prof), dims_.epistemic, dims_.epistemic, c);
  mov(S(r0_), S(c));
  ret();
}

void Gen::callCalibFind(CellRef prof, CellRef obsRec, CellRef keyHash,
                        CellRef out) {
  mov(S(a0_), S(prof));
  mov(S(a1_), S(obsRec));
  if (keyHash == zero_)
    movC(a2_, zero_);
  else
    mov(S(a2_), S(keyHash));
  callLabel(routineLabel(rtCalibFind_, &Gen::emitRtCalibFind));
  mov(S(out), S(r0_));
}

void Gen::callCalibEnsure(CellRef prof, CellRef obsRec, CellRef keyHash,
                          CellRef policyMaster, CellRef out) {
  mov(S(a0_), S(prof));
  mov(S(a1_), S(obsRec));
  if (keyHash == zero_)
    movC(a2_, zero_);
  else
    mov(S(a2_), S(keyHash));
  mov(S(a3_), S(policyMaster));
  callLabel(routineLabel(rtCalibEnsure_, &Gen::emitRtCalibEnsure));
  mov(S(out), S(r0_));
}

void Gen::emitSourceDropRetiredToCalib(CellRef prof, CellRef chain) {
  const CellRef cur = reg(), nxt = reg(), cal = reg();
  const CellRef loop = newLabel(), done = newLabel(), noCal = newLabel(),
                nextStep = newLabel();
  mov(S(cur), S(chain));
  place(loop);
  branchIfZero(cur, done);
  mov(S(nxt), S(rd(D(cur), dims_.epistemic)));
  breakOp(D(cur), dims_.epistemic);
  callCalibFind(prof, cur, zero_, cal);
  branchIfZero(cal, noCal);
  emitAppendTail(D(cal), dims_.trust, dims_.trust, cur);
  place(noCal);
  place(nextStep);
  mov(S(cur), S(nxt));
  jump(loop);
  place(done);
}

void Gen::emitSourceDropTrimCalib(CellRef prof, CellRef retained) {
  const CellRef n = reg(), c = reg(), r = reg(), over = reg(), pin = reg(),
                view = reg(), t = reg(), eq = reg();
  const CellRef tallyC = newLabel(), tallyR = newLabel(),
                nextTallyC = newLabel(), counted = newLabel(),
                trim = newLabel(), scanC = newLabel(), scanR = newLabel(),
                nextRec = newLabel(), nextScanC = newLabel(),
                trimmed = newLabel(), noView = newLabel();
  const auto find = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };
  movC(n, zero_);
  mov(S(c), S(rd(D(prof), dims_.epistemic)));
  place(tallyC);
  branchIfZero(c, counted);
  emit(OpcodeKind::Eq, "cal?", {D(c), S(cStr(std::string(kCalibRecordName)))},
       {eq});
  requireTrue(eq, nextTallyC);
  mov(S(r), S(rd(D(c), dims_.trust)));
  place(tallyR);
  branchIfZero(r, nextTallyC);
  emit(OpcodeKind::Add, "n+", {S(n), S(one_)}, {n});
  mov(S(r), S(rd(D(r), dims_.trust)));
  jump(tallyR);
  place(nextTallyC);
  mov(S(c), S(rd(D(c), dims_.epistemic)));
  jump(tallyC);
  place(counted);

  place(trim);
  emit(OpcodeKind::Gt, "over?", {S(n), D(retained)}, {over});
  requireTrue(over, trimmed);
  mov(S(c), S(rd(D(prof), dims_.epistemic)));
  place(scanC);
  branchIfZero(c, trimmed);
  emit(OpcodeKind::Eq, "cal?", {D(c), S(cStr(std::string(kCalibRecordName)))},
       {eq});
  requireTrue(eq, nextScanC);
  mov(S(r), S(rd(D(c), dims_.trust)));
  place(scanR);
  branchIfZero(r, nextScanC);
  find(r, kObsPinned, pin);
  branchIfZero(pin, nextRec);
  emit(OpcodeKind::Eq, "pinned?", {D(pin), S(true_)}, {t});
  branch(S(t), nextRec);
  find(r, kObsProfile, view);
  branchIfZero(view, noView);
  unlinkFromRank(view, core_.dims().clone);
  place(noView);
  unlinkFromRank(r, dims_.trust);
  emit(OpcodeKind::Sub, "n-", {S(n), S(one_)}, {n});
  jump(trim);
  place(nextRec);
  mov(S(r), S(rd(D(r), dims_.trust)));
  jump(scanR);
  place(nextScanC);
  mov(S(c), S(rd(D(c), dims_.epistemic)));
  jump(scanC);
  place(trimmed);
}

void Gen::emitResetCalibrations(CellRef prof, CellRef nextEpoch,
                                CellRef calibHashes) {
  const auto find = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };
  for (const auto counter :
       {kProfileGateRejectedFast, kProfileGateEventsFast,
        kProfileGateRejectedSlow, kProfileGateEventsSlow}) {
    const CellRef vc = reg(), skip = newLabel();
    find(prof, counter, vc);
    branchIfZero(vc, skip);
    mov(D(vc), S(cFloat(0.0)));
    place(skip);
  }
  const CellRef hashElem = reg(), c = reg(), eq = reg();
  const CellRef noList = newLabel(), loop = newLabel(), nextC = newLabel(),
                done = newLabel();
  movC(hashElem, zero_);
  branchIfZero(calibHashes, noList);
  mov(S(hashElem), S(rd(D(calibHashes), core_.dims().grab)));
  place(noList);

  mov(S(c), S(rd(D(prof), dims_.epistemic)));
  place(loop);
  branchIfZero(c, done);
  emit(OpcodeKind::Eq, "cal?", {D(c), S(cStr(std::string(kCalibRecordName)))},
       {eq});
  requireTrue(eq, nextC);

  // Subtract record.label_count from EpistemicLedgerCounter.entries if present.
  {
    const CellRef lc = reg(), positive = reg(), skipSub = newLabel();
    find(c, kCalibLabelCount, lc);
    branchIfZero(lc, skipSub);
    emit(OpcodeKind::Gt, "lc>0?", {D(lc), S(zero_)}, {positive});
    requireTrue(positive, skipSub);
    const CellRef ac = reg(), isLc = reg(), entries = reg(), diff = reg();
    const CellRef scanA = newLabel(), nextA = newLabel();
    mov(S(ac), S(rd(S(agentCell_), dims_.epistemic)));
    place(scanA);
    branchIfZero(ac, skipSub);
    emit(OpcodeKind::Eq, "lcnt?",
         {D(ac), S(cStr(std::string(kLedgerCounterRecordName)))}, {isLc});
    requireTrue(isLc, nextA);
    find(ac, kLedgerCounterField, entries);
    branchIfZero(entries, skipSub);
    emit(OpcodeKind::Sub, "ent-", {D(entries), D(lc)}, {diff});
    emit(OpcodeKind::Max, "ent>=0", {S(diff), S(zero_)}, {diff});
    mov(D(entries), S(diff));
    jump(skipSub);
    place(nextA);
    mov(S(ac), S(rd(D(ac), dims_.epistemic)));
    jump(scanA);
    place(skipSub);
  }

  // O(1) ledger head swap: break + link to a fresh empty `[]` list cell.
  {
    const CellRef freshList = reg();
    alloc(freshList);
    mov(D(freshList), S(cStr(std::string(kListContent))));
    CellRef vc;
    callSetField(c, std::string(kCalibLedger), freshList, vc);
  }
  putScalar(c, kCalibCalibrationEpoch, S(nextEpoch));
  putScalar(c, kCalibLabelCount, S(zero_));
  putScalar(c, kCalibNextOrdinal, S(zero_));
  putScalar(c, kCalibLedgerCells, S(zero_));
  for (const auto gate : {kCalibGateRejected, kCalibGateEvents}) {
    const CellRef vc = reg(), skip = newLabel();
    find(c, gate, vc);
    branchIfZero(vc, skip);
    mov(D(vc), S(cFloat(0.0)));
    place(skip);
  }
  {
    const CellRef skipHash = newLabel();
    branchIfZero(hashElem, skipHash);
    putScalar(c, kCalibKeyHash, D(hashElem));
    mov(S(hashElem), S(rd(D(hashElem), core_.dims().step)));
    place(skipHash);
  }
  // Reset (alpha, beta) = (prior_alpha, prior_beta) from policy_view -> master.
  {
    const CellRef pv = reg(), master = reg(), pa = reg(), pb = reg(),
                  noMaster = newLabel(), skipBeta = newLabel();
    find(c, kCalibPolicyView, pv);
    branchIfZero(pv, noMaster);
    headOf(pv, core_.dims().clone, master);
    find(master, "prior_alpha", pa);
    branchIfZero(pa, skipBeta);
    putScalar(c, kCalibAlpha, D(pa));
    place(skipBeta);
    find(master, "prior_beta", pb);
    branchIfZero(pb, noMaster);
    putScalar(c, kCalibBeta, D(pb));
    place(noMaster);
  }

  place(nextC);
  mov(S(c), S(rd(D(c), dims_.epistemic)));
  jump(loop);
  place(done);
}

void Gen::emitObserveRefusalHealth(CellRef prof, CellRef k, CellRef c,
                                   CellRef h, CellRef s, CellRef m) {
  const CellRef before = reg(), same = reg(), unchanged = newLabel();
  callHealth(prof, h, s, m, false_);
  mov(S(before), S(r0_));
  callHealthUpdate(prof, k, c, h);
  callHealth(prof, h, s, m, false_);
  emit(OpcodeKind::Eq, "st?", {S(before), S(r0_)}, {same});
  branch(S(same), unchanged);
  callBumpStateVersion();
  place(unchanged);
}

} // namespace xanadu::vagent::runtime::codegen
