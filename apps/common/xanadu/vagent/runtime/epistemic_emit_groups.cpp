/**
 * @file epistemic_emit_groups.cpp
 * @brief Emitters for audited dependence-group partitions (`I4-4`,
 *        `i4-d2-design.md` §3.1, `ML-2`): `rtResolveCandidateGroups_` and
 *        `groupEntry` (`$turn.groups` admission + diagnostic
 * `$turn.group_resolve`).
 */
#include <string>

#include "common/xanadu/vagent/runtime/compiler_gen.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_groups.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"

namespace xanadu::vagent::runtime::codegen {

void Gen::emitRtResolveCandidateGroups() {
  beginInternal(*rtResolveCandidateGroups_);
  const CellRef master = reg(), sources = reg();
  mov(S(master), S(a0_));
  mov(S(sources), S(a1_));

  const auto find = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };

  const CellRef outList = reg();
  alloc(outList);
  mov(D(outList), S(cStr(std::string(kListContent))));

  const CellRef s0 = reg(), collapse = newLabel(), emptyOut = newLabel();
  mov(S(s0), S(rd(D(sources), core_.dims().grab)));
  branchIfZero(s0, emptyOut);

  const CellRef vcMasterEp = reg(), vcGroups = reg(), g0 = reg();
  find(master, kPolicyGroupEpoch, vcMasterEp);
  branchIfZero(vcMasterEp, collapse);
  find(master, kPolicyGroups, vcGroups);
  branchIfZero(vcGroups, collapse);
  mov(S(g0), S(rd(D(vcGroups), core_.dims().grab)));
  branchIfZero(g0, collapse);

  // Check whether every supporting source in `sources` is assigned to an
  // admitted DependenceGroup in the active `group_epoch`. If ANY source is
  // unassigned, `ML-2` collapses the entire candidate pool to one implicit
  // group with `rho = 1.0`.
  {
    const CellRef s = reg(), g = reg(), m = reg(), vcEp = reg(), vcMem = reg(),
                  eq = reg(), sLoop = newLabel(), sDone = newLabel(),
                  gLoop = newLabel(), gNext = newLabel(), mLoop = newLabel(),
                  sMatched = newLabel();
    mov(S(s), S(s0));
    place(sLoop);
    branchIfZero(s, sDone);
    mov(S(g), S(g0));
    place(gLoop);
    branchIfZero(g, collapse);
    find(g, kGroupEpoch, vcEp);
    branchIfZero(vcEp, gNext);
    emit(OpcodeKind::Eq, "ep?", {D(vcEp), D(vcMasterEp)}, {eq});
    requireTrue(eq, gNext);
    find(g, kGroupMembers, vcMem);
    branchIfZero(vcMem, gNext);
    mov(S(m), S(rd(D(vcMem), core_.dims().grab)));
    place(mLoop);
    branchIfZero(m, gNext);
    textEq(D(m), D(s), eq);
    branch(S(eq), sMatched);
    mov(S(m), S(rd(D(m), core_.dims().step)));
    jump(mLoop);
    place(gNext);
    mov(S(g), S(rd(D(g), core_.dims().step)));
    jump(gLoop);
    place(sMatched);
    mov(S(s), S(rd(D(s), core_.dims().step)));
    jump(sLoop);
    place(sDone);
  }

  // All sources assigned: partition `sources` along admitted groups in
  // canonical `group_id` order (`groups` is stored sorted by `group_id`).
  {
    const CellRef g = reg(), vcEp = reg(), vcId = reg(), vcRho = reg(),
                  vcMem = reg(), s = reg(), m = reg(), eq = reg(),
                  matched = reg(), any = reg(), mc = reg(), rg = reg();
    const CellRef gLoop = newLabel(), gNext = newLabel(), sLoop = newLabel(),
                  sNext = newLabel(), mLoop = newLabel(), mNext = newLabel(),
                  sDone = newLabel(), gDone = newLabel();
    mov(S(g), S(g0));
    place(gLoop);
    branchIfZero(g, gDone);
    find(g, kGroupEpoch, vcEp);
    branchIfZero(vcEp, gNext);
    emit(OpcodeKind::Eq, "ep?", {D(vcEp), D(vcMasterEp)}, {eq});
    requireTrue(eq, gNext);
    find(g, kGroupId, vcId);
    find(g, kGroupRho, vcRho);
    find(g, kGroupMembers, vcMem);
    branchIfZero(vcId, gNext);
    branchIfZero(vcRho, gNext);
    branchIfZero(vcMem, gNext);

    alloc(matched);
    mov(D(matched), S(cStr(std::string(kListContent))));
    movC(any, false_);
    mov(S(s), S(s0));
    place(sLoop);
    branchIfZero(s, sDone);
    mov(S(m), S(rd(D(vcMem), core_.dims().grab)));
    place(mLoop);
    branchIfZero(m, sNext);
    textEq(D(m), D(s), eq);
    requireTrue(eq, mNext);
    alloc(mc);
    mov(D(mc), D(s));
    callListPush(matched, mc);
    movC(any, true_);
    jump(sNext);
    place(mNext);
    mov(S(m), S(rd(D(m), core_.dims().step)));
    jump(mLoop);
    place(sNext);
    mov(S(s), S(rd(D(s), core_.dims().step)));
    jump(sLoop);

    place(sDone);
    branchIfZero(any, gNext);
    alloc(rg);
    mov(D(rg), S(cStr(std::string(kGroupRecordName))));
    putScalar(rg, kGroupId, D(vcId));
    putScalar(rg, kGroupRho, D(vcRho));
    {
      CellRef vc;
      callSetField(rg, std::string(kGroupMembers), matched, vc);
    }
    callListPush(outList, rg);

    place(gNext);
    mov(S(g), S(rd(D(g), core_.dims().step)));
    jump(gLoop);
    place(gDone);
    movC(r0_, false_);
    mov(S(r1_), S(outList));
    ret();
  }

  place(collapse);
  {
    const CellRef matched = reg(), s = reg(), mc = reg(), rg = reg();
    const CellRef sLoop = newLabel(), sDone = newLabel();
    alloc(matched);
    mov(D(matched), S(cStr(std::string(kListContent))));
    mov(S(s), S(s0));
    place(sLoop);
    branchIfZero(s, sDone);
    alloc(mc);
    mov(D(mc), D(s));
    callListPush(matched, mc);
    mov(S(s), S(rd(D(s), core_.dims().step)));
    jump(sLoop);
    place(sDone);

    alloc(rg);
    mov(D(rg), S(cStr(std::string(kGroupRecordName))));
    putScalar(rg, kGroupId, S(cStr("")));
    putScalar(rg, kGroupRho, S(cFloat(1.0)));
    {
      CellRef vc;
      callSetField(rg, std::string(kGroupMembers), matched, vc);
    }
    callListPush(outList, rg);
    movC(r0_, true_);
    mov(S(r1_), S(outList));
    ret();
  }

  place(emptyOut);
  movC(r0_, false_);
  mov(S(r1_), S(outList));
  ret();
}

void Gen::callResolveCandidateGroups(CellRef master, CellRef sources,
                                     CellRef outCollapsed, CellRef outGroups) {
  mov(S(a0_), S(master));
  mov(S(a1_), S(sources));
  callLabel(routineLabel(rtResolveCandidateGroups_,
                         &Gen::emitRtResolveCandidateGroups));
  mov(S(outCollapsed), S(r0_));
  mov(S(outGroups), S(r1_));
}

void Gen::emitGroupEntry(CellRef entryLabel) {
  tail_  = std::nullopt;
  frame_ = nullptr;
  place(entryLabel);

  const FieldInfo &turn = fields_.at(std::string(kFieldTurn));
  const CellRef tp = reg(), gr = reg();
  const CellRef malformed = newLabel(), invalidPartition = newLabel(),
                doAdmit = newLabel();

  const auto find = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };

  mov(S(tp), S(rd(S(turn.nameCell), core_.dims().values)));

  // Diagnostic surface: `$turn.group_resolve` runs `rtResolveCandidateGroups_`
  // in a rolled-back read-only turn for tests before `I4-6`.
  find(tp, kTurnGroupResolve, gr);
  branchIfZero(gr, doAdmit);
  {
    const CellRef vcPred = reg(), vcSources = reg(), predCell = reg(),
                  master = reg(), collapsed = reg(), resolved = reg(),
                  eq    = reg();
    const CellRef pLoop = newLabel(), pFound = newLabel();
    find(gr, kGroupResolvePredicate, vcPred);
    find(gr, kGroupResolveSources, vcSources);
    branchIfZero(vcPred, malformed);
    branchIfZero(vcSources, malformed);
    mov(S(predCell), S(rd(S(agentCell_), dims_.belief)));
    place(pLoop);
    branchIfZero(predCell, invalidPartition);
    textEq(D(predCell), D(vcPred), eq);
    branch(S(eq), pFound);
    mov(S(predCell), S(rd(D(predCell), dims_.belief)));
    jump(pLoop);
    place(pFound);
    mov(S(master), S(rd(D(predCell), dims_.epistemic)));
    branchIfZero(master, invalidPartition);
    callResolveCandidateGroups(master, vcSources, collapsed, resolved);
    putScalar(gr, kGroupResolveCollapsed, S(collapsed));
    {
      CellRef vc;
      callSetField(gr, std::string(kGroupResolveGroups), resolved, vc);
    }
    endObservation(kTurnResultNoChange);
  }

  place(doAdmit);
  find(tp, kTurnGroups, gr);
  branchIfZero(gr, malformed);

  const CellRef vcPred = reg(), vcDom = reg(), vcInGroups = reg(),
                vcIssuer = reg(), vcGrant = reg(), vcSeq = reg(),
                vcMaxSources = reg(), vcBoundInc = reg(), vcWall = reg(),
                vcExpectEp = reg();
  for (const auto &[fname, out] :
       {std::pair{kGroupTurnPredicate, vcPred},
        std::pair{kGroupTurnDomain, vcDom},
        std::pair{kGroupTurnGroups, vcInGroups},
        std::pair{kGroupTurnAuditIssuer, vcIssuer},
        std::pair{kGroupTurnAuditGrant, vcGrant},
        std::pair{kGroupTurnAuditSeq, vcSeq},
        std::pair{kGroupTurnMaxSources, vcMaxSources},
        std::pair{kGroupTurnBoundIncarnations, vcBoundInc}}) {
    find(gr, fname, out);
    branchIfZero(out, malformed);
  }
  find(gr, kGroupTurnAuditWall, vcWall);
  find(gr, kGroupTurnExpectEpoch, vcExpectEp);

  // Locate predicate and its policy master.
  const CellRef predCell = reg(), master = reg(), vcMasterDom = reg(),
                vcMasterEp = reg(), eq = reg();
  {
    const CellRef pLoop = newLabel(), pFound = newLabel();
    mov(S(predCell), S(rd(S(agentCell_), dims_.belief)));
    place(pLoop);
    branchIfZero(predCell, invalidPartition);
    textEq(D(predCell), D(vcPred), eq);
    branch(S(eq), pFound);
    mov(S(predCell), S(rd(D(predCell), dims_.belief)));
    jump(pLoop);
    place(pFound);
    mov(S(master), S(rd(D(predCell), dims_.epistemic)));
    branchIfZero(master, invalidPartition);
    find(master, kPolicyDomain, vcMasterDom);
    branchIfZero(vcMasterDom, invalidPartition);
    textEq(D(vcMasterDom), D(vcDom), eq);
    requireTrue(eq, invalidPartition);
    find(master, kPolicyGroupEpoch, vcMasterEp);
    branchIfZero(vcMasterEp, invalidPartition);
    const CellRef noExp = newLabel();
    branchIfZero(vcExpectEp, noExp);
    emit(OpcodeKind::Eq, "eep?", {D(vcMasterEp), D(vcExpectEp)}, {eq});
    requireTrue(eq, invalidPartition);
    place(noExp);
  }

  // Validate non-empty disjoint partition before mutating state.
  const CellRef inGroup0 = reg();
  mov(S(inGroup0), S(rd(D(vcInGroups), core_.dims().grab)));
  branchIfZero(inGroup0, invalidPartition);
  {
    const CellRef g = reg(), g2 = reg(), gId = reg(), g2Id = reg(),
                  gRho = reg(), rhoV = reg(), ge0 = reg(), le1 = reg(),
                  rhoOk = reg(), gMem = reg(), m = reg(), m2 = reg(),
                  g2Mem = reg(), prof = reg(), vcRet = reg();
    const CellRef gLoop = newLabel(), gDone = newLabel(), g2Loop = newLabel(),
                  g2Done = newLabel(), mLoop = newLabel(), mDone = newLabel(),
                  m2Loop = newLabel(), m2Done = newLabel(),
                  g2mLoop = newLabel(), g2mNext = newLabel(),
                  g2mNextGroup = newLabel(), g2mDone = newLabel(),
                  profOk = newLabel();

    mov(S(g), S(inGroup0));
    place(gLoop);
    branchIfZero(g, gDone);
    find(g, kGroupTurnGroupId, gId);
    find(g, kGroupTurnRho, gRho);
    find(g, kGroupTurnMembers, gMem);
    branchIfZero(gId, invalidPartition);
    branchIfZero(gRho, invalidPartition);
    branchIfZero(gMem, invalidPartition);

    textEq(D(gId), S(cStr("")), eq);
    branch(S(eq), invalidPartition);

    emit(OpcodeKind::Add, "rho", {D(gRho), S(cFloat(0.0))}, {rhoV});
    emit(OpcodeKind::Gte, "r>=0", {S(rhoV), S(cFloat(0.0))}, {ge0});
    emit(OpcodeKind::Lte, "r<=1", {S(rhoV), S(cFloat(1.0))}, {le1});
    emit(OpcodeKind::And, "rok", {S(ge0), S(le1)}, {rhoOk});
    requireTrue(rhoOk, invalidPartition);

    mov(S(m), S(rd(D(gMem), core_.dims().grab)));
    branchIfZero(m, invalidPartition);

    // Unique group_id across subsequent groups.
    mov(S(g2), S(rd(D(g), core_.dims().step)));
    place(g2Loop);
    branchIfZero(g2, g2Done);
    find(g2, kGroupTurnGroupId, g2Id);
    branchIfZero(g2Id, invalidPartition);
    textEq(D(gId), D(g2Id), eq);
    branch(S(eq), invalidPartition);
    mov(S(g2), S(rd(D(g2), core_.dims().step)));
    jump(g2Loop);
    place(g2Done);

    // Validate each member: bound, non-retired, and disjoint across remaining
    // members of this group and all subsequent groups.
    place(mLoop);
    branchIfZero(m, mDone);
    mov(S(a0_), S(vcBoundInc));
    mov(S(a1_), D(m));
    callLabel(rtFind_);
    branchIfZero(r0_, invalidPartition);

    callProfileFind(m, prof);
    branchIfZero(prof, profOk);
    find(prof, kProfileRetired, vcRet);
    branchIfZero(vcRet, profOk);
    emit(OpcodeKind::Eq, "ret?", {D(vcRet), S(true_)}, {eq});
    branch(S(eq), invalidPartition);
    place(profOk);

    mov(S(m2), S(rd(D(m), core_.dims().step)));
    place(m2Loop);
    branchIfZero(m2, m2Done);
    textEq(D(m), D(m2), eq);
    branch(S(eq), invalidPartition);
    mov(S(m2), S(rd(D(m2), core_.dims().step)));
    jump(m2Loop);
    place(m2Done);

    mov(S(g2), S(rd(D(g), core_.dims().step)));
    place(g2mLoop);
    branchIfZero(g2, g2mDone);
    find(g2, kGroupTurnMembers, g2Mem);
    branchIfZero(g2Mem, invalidPartition);
    mov(S(m2), S(rd(D(g2Mem), core_.dims().grab)));
    place(g2mNext);
    branchIfZero(m2, g2mNextGroup);
    textEq(D(m), D(m2), eq);
    branch(S(eq), invalidPartition);
    mov(S(m2), S(rd(D(m2), core_.dims().step)));
    jump(g2mNext);
    place(g2mNextGroup);
    mov(S(g2), S(rd(D(g2), core_.dims().step)));
    jump(g2mLoop);
    place(g2mDone);

    mov(S(m), S(rd(D(m), core_.dims().step)));
    jump(mLoop);
    place(mDone);

    mov(S(g), S(rd(D(g), core_.dims().step)));
    jump(gLoop);
    place(gDone);
  }

  // Unlink previous `DependenceGroup.members` clone occurrences from their
  // `profile + d.clone` chains before swapping `master.groups`.
  {
    const CellRef vcOldGroups = reg(), og = reg(), vcOldMem = reg(), om = reg(),
                  nxtOm  = reg();
    const CellRef ogLoop = newLabel(), ogDone = newLabel(), ogNext = newLabel(),
                  omLoop = newLabel();
    find(master, kPolicyGroups, vcOldGroups);
    branchIfZero(vcOldGroups, ogDone);
    mov(S(og), S(rd(D(vcOldGroups), core_.dims().grab)));
    place(ogLoop);
    branchIfZero(og, ogDone);
    find(og, kGroupMembers, vcOldMem);
    branchIfZero(vcOldMem, ogNext);
    mov(S(om), S(rd(D(vcOldMem), core_.dims().grab)));
    place(omLoop);
    branchIfZero(om, ogNext);
    mov(S(nxtOm), S(rd(D(om), core_.dims().step)));
    unlinkFromRank(om, core_.dims().clone);
    mov(S(om), S(nxtOm));
    jump(omLoop);
    place(ogNext);
    mov(S(og), S(rd(D(og), core_.dims().step)));
    jump(ogLoop);
    place(ogDone);
  }

  // Bump `master.group_epoch` by 1.
  const CellRef nextEpoch = reg();
  emit(OpcodeKind::Add, "ge+", {D(vcMasterEp), S(one_)}, {nextEpoch});
  mov(D(vcMasterEp), S(nextEpoch));

  // Build new `DependenceGroup` records sorted by `group_id`.
  const CellRef newGroupsList = reg();
  alloc(newGroupsList);
  mov(D(newGroupsList), S(cStr(std::string(kListContent))));
  {
    const CellRef g = reg(), gId = reg(), gRho = reg(), gMem = reg(), m = reg(),
                  vcMInc = reg(), prof = reg(), mClone = reg(),
                  membersList = reg(), groupRec = reg();
    const CellRef gLoop = newLabel(), gDone = newLabel(), mLoop = newLabel(),
                  mDone = newLabel();

    mov(S(g), S(inGroup0));
    place(gLoop);
    branchIfZero(g, gDone);
    find(g, kGroupTurnGroupId, gId);
    find(g, kGroupTurnRho, gRho);
    find(g, kGroupTurnMembers, gMem);

    alloc(membersList);
    mov(D(membersList), S(cStr(std::string(kListContent))));
    mov(S(m), S(rd(D(gMem), core_.dims().grab)));
    place(mLoop);
    branchIfZero(m, mDone);
    mov(S(a0_), S(vcBoundInc));
    mov(S(a1_), D(m));
    callLabel(rtFind_);
    mov(S(vcMInc), S(r0_));
    emitProfileFor(m, vcMInc, vcMaxSources, prof);

    alloc(mClone);
    mov(D(mClone), D(m));
    {
      const CellRef oldC = reg(), loneC = newLabel();
      mov(S(oldC), S(rd(D(prof), core_.dims().clone)));
      breakOp(D(prof), core_.dims().clone);
      linkOp(D(prof), core_.dims().clone, D(mClone));
      branchIfZero(oldC, loneC);
      linkOp(D(mClone), core_.dims().clone, D(oldC));
      place(loneC);
    }
    callListPush(membersList, mClone);
    mov(S(m), S(rd(D(m), core_.dims().step)));
    jump(mLoop);
    place(mDone);

    alloc(groupRec);
    mov(D(groupRec), S(cStr(std::string(kGroupRecordName))));
    const auto setVal = [&](std::string_view fname, Opd val) {
      CellRef vc;
      callSetField(groupRec, std::string(fname), std::nullopt, vc);
      mov(D(vc), val);
    };
    setVal(kGroupId, D(gId));
    setVal(kGroupDomain, D(vcDom));
    setVal(kGroupEpoch, S(nextEpoch));
    setVal(kGroupRho, D(gRho));
    setVal(kGroupAuditIssuer, D(vcIssuer));
    setVal(kGroupAuditGrant, D(vcGrant));
    setVal(kGroupAuditSeq, D(vcSeq));
    {
      const CellRef noW = newLabel();
      branchIfZero(vcWall, noW);
      setVal(kGroupAuditWall, D(vcWall));
      place(noW);
    }
    {
      CellRef vc;
      callSetField(groupRec, std::string(kGroupMembers), membersList, vc);
    }

    // Insert `groupRec` into `newGroupsList` in ascending `group_id` order.
    {
      const CellRef prev = reg(), cur = reg(), cId = reg(), lt = reg();
      const CellRef scan = newLabel(), atHead = newLabel(),
                    insertBefore = newLabel(), appendTail = newLabel(),
                    inserted = newLabel();
      movC(prev, zero_);
      mov(S(cur), S(rd(D(newGroupsList), core_.dims().grab)));
      place(scan);
      branchIfZero(cur, appendTail);
      find(cur, kGroupId, cId);
      emit(OpcodeKind::Lt, "gid<", {D(gId), D(cId)}, {lt});
      branch(S(lt), insertBefore);
      mov(S(prev), S(cur));
      mov(S(cur), S(rd(D(cur), core_.dims().step)));
      jump(scan);

      place(insertBefore);
      branchIfZero(prev, atHead);
      breakOp(D(prev), core_.dims().step);
      linkOp(D(prev), core_.dims().step, D(groupRec));
      linkOp(D(groupRec), core_.dims().step, D(cur));
      jump(inserted);

      place(atHead);
      breakOp(D(newGroupsList), core_.dims().grab);
      linkOp(D(newGroupsList), core_.dims().grab, D(groupRec));
      linkOp(D(groupRec), core_.dims().step, D(cur));
      jump(inserted);

      place(appendTail);
      callListPush(newGroupsList, groupRec);
      place(inserted);
    }

    mov(S(g), S(rd(D(g), core_.dims().step)));
    jump(gLoop);
    place(gDone);
  }

  {
    CellRef vc;
    callSetField(master, std::string(kPolicyGroups), newGroupsList, vc);
  }
  callBumpStateVersion();
  endObservation(kTurnResultCommitted);

  place(invalidPartition);
  endObservation(kTurnResultInvalidDependencePartition);

  place(malformed);
  endObservation(kTurnResultIngestionFault);
}

} // namespace xanadu::vagent::runtime::codegen
