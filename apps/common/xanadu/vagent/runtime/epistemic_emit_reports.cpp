/**
 * @file epistemic_emit_reports.cpp
 * @brief Emitter for authenticated sensor health reports (P19 I3-3d,
 *        design 6.1): `deviceReportEntry`, reading `$turn.report` alone.
 *
 * Replay floor (`report_floor`), per-origin device reason bound (`Rd`),
 * device-only audit eviction, F28 repeat merge and the shared isolate body all
 * run as atomic Vortex IR so every state transition rolls back on refusal and
 * survives checkpoint, resume and upgrade.
 */
#include <functional>

#include "common/xanadu/vagent/runtime/compiler_gen.hpp"

namespace xanadu::vagent::runtime::codegen {

void Gen::emitDeviceReportEntry(CellRef entryLabel) {
  tail_  = std::nullopt;
  frame_ = nullptr;
  place(entryLabel);
  const FieldInfo &turn   = fields_.at(std::string(kFieldTurn));
  const auto &values      = core_.dims().values;
  const auto &grab        = core_.dims().grab;
  const auto &step        = core_.dims().step;
  const CellRef malformed = newLabel(), record = newLabel();

  const auto find = [&](CellRef rec, std::string_view name, CellRef out) {
    mov(S(a0_), S(rec));
    movC(a1_, cStr(std::string(name)));
    callLabel(rtFind_);
    mov(S(out), S(r0_));
  };
  const auto isText = [&](CellRef vc, std::string_view text, CellRef out) {
    emit(OpcodeKind::Eq, "", {D(vc), S(cStr(std::string(text)))}, {out});
  };
  const auto forEach = [&](CellRef list, CellRef exit,
                           const std::function<void(CellRef, CellRef)> &body) {
    const CellRef e = reg(), nxt = reg(), loop = newLabel(), next = newLabel();
    mov(S(e), S(rd(D(list), grab)));
    place(loop);
    branchIfZero(e, exit);
    mov(S(nxt), S(rd(D(e), step)));
    body(e, next);
    place(next);
    mov(S(e), S(nxt));
    jump(loop);
    place(exit);
  };
  const auto fieldIs = [&](CellRef e, std::string_view name, Opd expected,
                           CellRef out) {
    callFieldIs(e, name, expected, out);
  };
  const auto setTo = [&](CellRef rec, std::string_view name, Opd value) {
    CellRef vc;
    callSetField(rec, std::string(name), std::nullopt, vc);
    mov(D(vc), value);
  };
  const auto setIfPresent = [&](CellRef rec, std::string_view name,
                                CellRef source) {
    const CellRef skip = newLabel();
    branchIfZero(source, skip);
    setTo(rec, name, D(source));
    place(skip);
  };

  const CellRef tp = reg(), rr = reg();
  mov(S(tp), S(rd(S(turn.nameCell), values)));
  find(tp, kTurnReport, rr);
  branchIfZero(rr, malformed);

  const CellRef who = reg(), vcInc = reg(), vcSeq = reg(), vcAction = reg(),
                vcCode = reg(), vcMax = reg(), vcRetained = reg(),
                vcDevReasons = reg(), vcActions = reg();
  for (const auto &[name, out] :
       {std::pair{kReportSource, who}, std::pair{kReportIncarnation, vcInc},
        std::pair{kReportSequence, vcSeq}, std::pair{kReportAction, vcAction},
        std::pair{kReportCode, vcCode}, std::pair{kReportMaxSources, vcMax},
        std::pair{kReportRetained, vcRetained},
        std::pair{kReportDeviceReasons, vcDevReasons},
        std::pair{kReportActions, vcActions}}) {
    find(rr, name, out);
    branchIfZero(out, malformed);
  }
  const CellRef vcReasonKind = reg(), vcFreeze = reg(), vcIsolates = reg(),
                vcWall = reg();
  for (const auto &[name, out] :
       {std::pair{kReportReasonKind, vcReasonKind},
        std::pair{kReportFreeze, vcFreeze},
        std::pair{kReportIsolates, vcIsolates}, std::pair{kReportWall, vcWall}})
    find(rr, name, out);

  const CellRef isRaise = reg(), isClear = reg(), isFail = reg();
  isText(vcAction, kReportActionRaise, isRaise);
  isText(vcAction, kReportActionClear, isClear);
  isText(vcAction, kReportActionFail, isFail);
  {
    const CellRef valid = newLabel();
    branch(S(isRaise), valid);
    branch(S(isClear), valid);
    branch(S(isFail), valid);
    jump(malformed);
    place(valid);
  }

  // Profile lookup: `clear` on an absent profile is `NoChange`; `raise` and
  // `fail` create the profile within `max_sources` if absent.
  const CellRef prof = reg();
  {
    const CellRef doLookup = newLabel(), found = newLabel(),
                  absent = newLabel();
    branch(S(isClear), doLookup);
    emitProfileFor(who, vcInc, vcMax, prof);
    jump(found);
    place(doLookup);
    callProfileFind(who, prof);
    branchIfZero(prof, absent);
    jump(found);
    place(absent);
    endObservation(kTurnResultNoChange);
    place(found);
  }

  // Tombstones refuse `StaleIncarnation`; incarnation must match the profile.
  {
    const CellRef retired = reg(), t = reg(), live = newLabel();
    find(prof, kProfileRetired, retired);
    branchIfZero(retired, live);
    emit(OpcodeKind::Eq, "", {D(retired), S(true_)}, {t});
    requireTrue(t, live);
    endObservation(kTurnResultStaleIncarnation);
    place(live);
  }
  {
    const CellRef profInc = reg(), cmp = reg(), notStale = newLabel(),
                  incOk = newLabel();
    find(prof, kProfileIncarnation, profInc);
    branchIfZero(profInc, malformed);
    emit(OpcodeKind::Lt, "", {D(vcInc), D(profInc)}, {cmp});
    requireTrue(cmp, notStale);
    endObservation(kTurnResultStaleIncarnation);
    place(notStale);
    emit(OpcodeKind::Gt, "", {D(vcInc), D(profInc)}, {cmp});
    requireTrue(cmp, incOk);
    endObservation(kTurnResultUnboundIncarnation);
    place(incOk);
  }

  // Replay guard: absent `report_floor` allows sequence 0; otherwise strictly
  // above the stored floor.
  {
    const CellRef vcFloor = reg(), stale = reg(), fresh = newLabel();
    find(prof, kProfileReportFloor, vcFloor);
    branchIfZero(vcFloor, fresh);
    emit(OpcodeKind::Lte, "", {D(vcSeq), D(vcFloor)}, {stale});
    requireTrue(stale, fresh);
    endObservation(kTurnResultStaleSequence);
    place(fresh);
  }

  const auto intField = [&](std::string_view name, CellRef out) {
    const CellRef vc = reg(), none = newLabel(), done = newLabel();
    find(prof, name, vc);
    branchIfZero(vc, none);
    mov(S(out), D(vc));
    jump(done);
    place(none);
    movC(out, zero_);
    place(done);
  };

  const CellRef reasons = reg(), actions = reg(), actionSeq = reg(),
                seq = reg(), auditKind = reg(), isIsoAudit = reg();
  callEnsureList(prof, kProfileReasons, reasons);
  callEnsureList(prof, kProfileActions, actions);
  intField(kProfileActionSeq, actionSeq);
  emit(OpcodeKind::Add, "", {S(actionSeq), S(one_)}, {seq});
  movC(isIsoAudit, false_);

  const CellRef doClear = newLabel(), doRaiseOrFail = newLabel(),
                doIsolate = newLabel();
  branch(S(isClear), doClear);
  branch(S(isRaise), doRaiseOrFail);
  // `fail`: isolates only when the vocabulary row sets `isolates == true`.
  {
    const CellRef isoFlag = reg();
    branchIfZero(vcIsolates, doRaiseOrFail);
    emit(OpcodeKind::Eq, "", {D(vcIsolates), S(true_)}, {isoFlag});
    branch(S(isoFlag), doIsolate);
    jump(doRaiseOrFail);
  }

  // -- isolating fail: shared isolate body (design 6.1 / 5.1-16).
  place(doIsolate);
  {
    const CellRef vcFaulted = reg(), flag = reg(), open = newLabel();
    find(prof, kProfileFaulted, vcFaulted);
    branchIfZero(vcFaulted, open);
    emit(OpcodeKind::Eq, "", {D(vcFaulted), S(true_)}, {flag});
    requireTrue(flag, open);
    endObservation(kTurnResultNoChange);
    place(open);
    emitIsolateBody(prof, seq, vcRetained);
    movC(auditKind, cStr(std::string(kHealthKindDeviceIsolate)));
    movC(isIsoAudit, true_);
    jump(record);
  }

  // -- raise, or non-isolating fail (suspect).
  place(doRaiseOrFail);
  {
    const CellRef targetKind = reg(), kindReady = newLabel();
    {
      const CellRef fromVocab = newLabel();
      branchIfZero(isFail, fromVocab);
      movC(targetKind, cStr(std::string(kReasonKindSuspect)));
      jump(kindReady);
      place(fromVocab);
      branchIfZero(vcReasonKind, malformed);
      const CellRef ok = reg();
      isText(vcReasonKind, kReasonKindDegraded, ok);
      branch(S(ok), kindReady);
      isText(vcReasonKind, kReasonKindSuspect, ok);
      requireTrue(ok, malformed);
      place(kindReady);
    }
    // Load targetKind from vcReasonKind when `raise` took the fromVocab path.
    {
      const CellRef keep = newLabel();
      branch(S(isFail), keep);
      mov(S(targetKind), D(vcReasonKind));
      place(keep);
    }
    // Unique by (kind, code, origin == device); `NoChange` if already held.
    const CellRef scan = newLabel(), counted = newLabel();
    forEach(reasons, scan, [&](CellRef e, CellRef next) {
      const CellRef a = reg(), b = reg(), c = reg();
      fieldIs(e, kReasonOrigin, S(cStr(std::string(kReasonOriginDevice))), a);
      requireTrue(a, next);
      fieldIs(e, kReasonKind, S(targetKind), b);
      requireTrue(b, next);
      fieldIs(e, kReasonCode, D(vcCode), c);
      requireTrue(c, next);
      endObservation(kTurnResultNoChange);
    });
    // Per-origin device bound `Rd` (A21): never touches `R - 1` or `Re`, no
    // eviction.
    const CellRef devCount = reg(), full = reg(), room = newLabel();
    movC(devCount, zero_);
    forEach(reasons, counted, [&](CellRef e, CellRef next) {
      const CellRef a = reg();
      fieldIs(e, kReasonOrigin, S(cStr(std::string(kReasonOriginDevice))), a);
      requireTrue(a, next);
      emit(OpcodeKind::Add, "", {S(devCount), S(one_)}, {devCount});
    });
    emit(OpcodeKind::Gte, "", {S(devCount), D(vcDevReasons)}, {full});
    requireTrue(full, room);
    endObservation(kTurnResultHealthReasonsFull);
    place(room);

    const CellRef entry = reg();
    alloc(entry);
    mov(D(entry), S(cStr("Reason")));
    markRecord(entry);
    setTo(entry, kReasonKind, S(targetKind));
    setTo(entry, kReasonCode, D(vcCode));
    setTo(entry, kReasonOrigin, S(cStr(std::string(kReasonOriginDevice))));
    setTo(entry, kReasonIssuer, D(who));
    setTo(entry, kReasonIncarnation, D(vcInc));
    setIfPresent(entry, kReasonWall, vcWall);
    {
      const CellRef frz = reg(), noFrz = newLabel();
      branchIfZero(vcFreeze, noFrz);
      emit(OpcodeKind::Eq, "", {D(vcFreeze), S(true_)}, {frz});
      requireTrue(frz, noFrz);
      setTo(entry, kReasonFreeze, S(true_));
      place(noFrz);
    }
    callListPush(reasons, entry);
    movC(auditKind, cStr(std::string(kHealthKindDeviceRaise)));
    jump(record);
  }

  // -- clear: remove `device`-origin reasons with `code` (any kind), never
  //    operator or evidence reasons, never unlatch.
  place(doClear);
  {
    const CellRef removedAny = reg(), done = newLabel(), nothing = newLabel();
    movC(removedAny, zero_);
    forEach(reasons, done, [&](CellRef e, CellRef next) {
      const CellRef a = reg(), b = reg();
      fieldIs(e, kReasonOrigin, S(cStr(std::string(kReasonOriginDevice))), a);
      requireTrue(a, next);
      fieldIs(e, kReasonCode, D(vcCode), b);
      requireTrue(b, next);
      emitListRemove(reasons, e);
      movC(removedAny, one_);
    });
    branchIfZero(removedAny, nothing);
    movC(auditKind, cStr(std::string(kHealthKindDeviceClear)));
    jump(record);
    place(nothing);
    endObservation(kTurnResultNoChange);
  }

  // -- commit bookkeeping: floor, action_seq, device-only audit list, cells.
  place(record);
  {
    putScalar(prof, kProfileReportFloor, D(vcSeq));
    putScalar(prof, kProfileActionSeq, S(seq));
    const CellRef noMerge = newLabel(), committed = newLabel(),
                  append = newLabel(), haveVictim = newLabel(),
                  settled = newLabel();
    // F28 repeat merge for `device_raise` and `device_clear`; never merge
    // `device_isolate`.
    branch(S(isIsoAudit), noMerge);
    {
      const CellRef merged = reg();
      callAuditMerge(actions, S(auditKind), D(vcCode), D(who), merged);
      branch(S(merged), committed);
    }
    place(noMerge);
    const CellRef n = reg(), over = reg(), victim = reg();
    callListCount(actions, n);
    emit(OpcodeKind::Gte, "", {S(n), D(vcActions)}, {over});
    requireTrue(over, append);

    // At bound `A`: device entries evict ONLY device entries: oldest
    // `device_raise` / `device_clear` first, then oldest non-live-fault
    // `device_isolate`, never an operator entry (drop the new audit entry if
    // none is evictable).
    movC(victim, zero_);
    const CellRef pass1Done = newLabel(), pass2Done = newLabel();
    forEach(actions, pass1Done, [&](CellRef e, CellRef next) {
      const CellRef a = reg(), b = reg(), hit = newLabel();
      fieldIs(e, kReasonKind, S(cStr(std::string(kHealthKindDeviceRaise))), a);
      branch(S(a), hit);
      fieldIs(e, kReasonKind, S(cStr(std::string(kHealthKindDeviceClear))), b);
      requireTrue(b, next);
      place(hit);
      mov(S(victim), S(e));
      jump(pass1Done);
    });
    {
      const CellRef pass2 = newLabel();
      branchIfZero(victim, pass2);
      jump(haveVictim);
      place(pass2);
    }
    {
      const CellRef faultSeq = reg();
      intField(kProfileFaultSeq, faultSeq);
      forEach(actions, pass2Done, [&](CellRef e, CellRef next) {
        const CellRef a = reg(), vc = reg(), live = reg();
        fieldIs(e, kReasonKind, S(cStr(std::string(kHealthKindDeviceIsolate))),
                a);
        requireTrue(a, next);
        find(e, kActionSeq, vc);
        emit(OpcodeKind::Eq, "", {D(vc), S(faultSeq)}, {live});
        branch(S(live), next);
        mov(S(victim), S(e));
        jump(pass2Done);
      });
      branchIfZero(victim, settled);
    }
    place(haveVictim);
    emitListRemove(actions, victim);
    place(append);
    const CellRef entry = reg();
    alloc(entry);
    mov(D(entry), S(cStr("Action")));
    markRecord(entry);
    setTo(entry, kActionSeq, S(seq));
    setTo(entry, kReasonKind, S(auditKind));
    setTo(entry, kReasonCode, D(vcCode));
    setTo(entry, kReasonIssuer, D(who));
    setTo(entry, kReasonIncarnation, D(vcInc));
    setTo(entry, kActionCount, S(one_));
    setIfPresent(entry, kReasonWall, vcWall);
    callListPush(actions, entry);
    place(settled);
    place(committed);
    emitHealthCellsRecompute(prof, reasons, actions);
    callBumpStateVersion();
    endObservation(kTurnResultCommitted);
  }
  place(malformed);
  endObservation(kTurnResultIngestionFault);
}

} // namespace xanadu::vagent::runtime::codegen
