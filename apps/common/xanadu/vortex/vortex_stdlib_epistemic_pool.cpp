/**
 * @file vortex_stdlib_epistemic_pool.cpp
 * @brief P19 I4-3 pure-opcode epistemic summation, correlation-discounted
 * pooling, and threshold/guard routines (`std:epistemic`).
 *
 * Compiled with `-ffp-contract=off` (`I4-D1` §5.1). All arithmetic executes as
 * pure Vortex VM opcodes inside `ScopedEvaluate` (`I4-D2` §6.2).
 */
#include "common/xanadu/vortex/epistemic_op_emitter.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"

#include <cfloat>
#include <limits>
#include <utility>
#include <vector>

static_assert(FLT_EVAL_METHOD == 0,
              "I4-D1 requires IEEE binary64 without excess precision");

namespace zigzag::vortex {

namespace {

constexpr double kHalf        = 0.5;
constexpr double kClampEpsMin = 1.0e-300;
constexpr double kPow2Neg49   = 0x1p-49; // 16 * 2^-53
constexpr double kPow2Neg48   = 0x1p-48;
constexpr double kFour        = 4.0;

} // namespace

// -- I4-3 Pure-Opcode Emitters ------------------------------------------------

EpistemicSubgraph emitGuardedAdd(EpistemicOpEmitter &e, CellRef lhsReg,
                                 CellRef rhsReg, CellRef outReg,
                                 CellRef refuseNumericOp) {
  const CellRef cHalf       = e.constFloat("c_half", kHalf);
  const CellRef cDblMaxHalf = e.constFloat(
      "c_dbl_max_half", std::numeric_limits<double>::max() * kHalf);

  const CellRef ha  = e.allocTemp("Float");
  const CellRef hb  = e.allocTemp("Float");
  const CellRef hs  = e.allocTemp("Float");
  const CellRef ahs = e.allocTemp("Float");

  EpistemicSeq seq(e);
  seq.add(e.op(OpcodeKind::Mul, {lhsReg, cHalf}, {ha}));
  seq.add(e.op(OpcodeKind::Mul, {rhsReg, cHalf}, {hb}));
  seq.add(e.op(OpcodeKind::Add, {ha, hb}, {hs}));
  seq.add(e.op(OpcodeKind::Abs, {hs}, {ahs}));
  emitRequireCmp(e, seq, OpcodeKind::Lte, ahs, cDblMaxHalf, refuseNumericOp);
  seq.add(e.op(OpcodeKind::Add, {lhsReg, rhsReg}, {outReg}));
  return seq.subgraph();
}

EpistemicSubgraph emitNeumaierStep(EpistemicOpEmitter &e, CellRef sReg,
                                   CellRef cReg, CellRef termReg,
                                   CellRef refuseNumericOp) {
  const CellRef t    = e.allocTemp("Float");
  const CellRef absS = e.allocTemp("Float");
  const CellRef absX = e.allocTemp("Float");
  const CellRef d1   = e.allocTemp("Float");
  const CellRef d2   = e.allocTemp("Float");
  const CellRef cond = e.allocTemp("Bool");

  const CellRef joinNop = e.mintNop();

  EpistemicSeq bigArm(e);
  bigArm.add(e.op(OpcodeKind::Sub, {sReg, t}, {d1}));
  bigArm.add(e.op(OpcodeKind::Add, {d1, termReg}, {d2}));
  bigArm.add(e.op(OpcodeKind::Add, {cReg, d2}, {cReg}));
  bigArm.jumpTo(joinNop);

  EpistemicSeq seq(e);
  seq.append(emitGuardedAdd(e, sReg, termReg, t, refuseNumericOp));
  seq.add(e.op(OpcodeKind::Abs, {sReg}, {absS}));
  seq.add(e.op(OpcodeKind::Abs, {termReg}, {absX}));
  seq.add(e.op(OpcodeKind::Gte, {absS, absX}, {cond}));
  seq.add(e.branch(cond, bigArm.entry()));
  seq.add(e.op(OpcodeKind::Sub, {termReg, t}, {d1}));
  seq.add(e.op(OpcodeKind::Add, {d1, sReg}, {d2}));
  seq.add(e.op(OpcodeKind::Add, {cReg, d2}, {cReg}));
  seq.jumpTo(joinNop);

  EpistemicSeq tail(e);
  tail.add(e.copy(t, sReg));
  e.spin(joinNop, tail.entry());
  return {seq.entry(), tail.tail()};
}

EpistemicSubgraph emitSumC(EpistemicOpEmitter &e, CellRef listPinReg,
                           CellRef outSumReg, CellRef refuseNumericOp) {
  const CellRef cZero    = e.constFloat("c_zero", 0.0);
  const CellRef navFirst = e.constStr("nav_first", "first");
  const CellRef navNext  = e.constStr("nav_next", "next");

  const CellRef s     = e.allocTemp("Float");
  const CellRef c     = e.allocTemp("Float");
  const CellRef x     = e.allocTemp("Float");
  const CellRef cur   = e.allocTemp("Cursor");
  const CellRef found = e.allocTemp("Bool");

  const CellRef doneNop = e.mintNop();

  EpistemicSeq loopSeq(e);
  loopSeq.add(e.op(OpcodeKind::Deref, {cur}, {x}));
  loopSeq.append(emitNeumaierStep(e, s, c, x, refuseNumericOp));
  loopSeq.add(e.op(OpcodeKind::Link, {cur, navNext}, {cur, found}));
  loopSeq.add(e.branch(found, loopSeq.entry()));
  loopSeq.jumpTo(doneNop);

  EpistemicSeq seq(e);
  seq.add(e.copy(cZero, s));
  seq.add(e.copy(cZero, c));
  seq.add(e.op(OpcodeKind::Point, {listPinReg}, {cur}));
  seq.add(e.op(OpcodeKind::Link, {cur, navFirst}, {cur, found}));
  seq.add(e.branch(found, loopSeq.entry()));
  seq.jumpTo(doneNop);

  EpistemicSeq tail(e);
  tail.append(emitGuardedAdd(e, s, c, outSumReg, refuseNumericOp));
  e.spin(doneNop, tail.entry());
  return {seq.entry(), tail.tail()};
}

EpistemicSubgraph emitNEff(EpistemicOpEmitter &e, CellRef gReg, CellRef rhoReg,
                           CellRef outNEffReg, CellRef refuseInvalidOp) {
  const CellRef cZero = e.constFloat("c_zero", 0.0);
  const CellRef cOne  = e.constFloat("c_one", 1.0);

  const CellRef gm1  = e.allocTemp("Float");
  const CellRef prod = e.allocTemp("Float");
  const CellRef den  = e.allocTemp("Float");

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, gReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, rhoReg, refuseInvalidOp));
  emitRequireCmp(e, seq, OpcodeKind::Gte, gReg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, rhoReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, rhoReg, cOne, refuseInvalidOp);
  seq.add(e.op(OpcodeKind::Sub, {gReg, cOne}, {gm1}));
  seq.add(e.op(OpcodeKind::Mul, {gm1, rhoReg}, {prod}));
  seq.add(e.op(OpcodeKind::Add, {cOne, prod}, {den}));
  seq.add(e.op(OpcodeKind::Div, {gReg, den}, {outNEffReg}));
  return seq.subgraph();
}

EpistemicSubgraph emitPool(EpistemicOpEmitter &e, CellRef groupsPinReg,
                           CellRef epsReg, bool computeGuard, CellRef outSReg,
                           CellRef outWReg, CellRef outWcReg, CellRef outAReg,
                           CellRef outNeffReg, CellRef refuseInvalidOp,
                           CellRef refuseNumericOp) {
  const CellRef cZero   = e.constFloat("c_zero", 0.0);
  const CellRef cHalf   = e.constFloat("c_half", kHalf);
  const CellRef cOne    = e.constFloat("c_one", 1.0);
  const CellRef cEpsMin = e.constFloat("c_eps_min", kClampEpsMin);

  const CellRef navFirst   = e.constStr("nav_first", "first");
  const CellRef navNext    = e.constStr("nav_next", "next");
  const CellRef navRho     = e.constStr("nav_rho", ".rho");
  const CellRef navMembers = e.constStr("nav_members", ".members");
  const CellRef navW       = e.constStr("nav_w", ".w");
  const CellRef navWc      = e.constStr("nav_one_minus_w", ".one_minus_w");

  const CellRef grpCur   = e.allocTemp("Cursor");
  const CellRef memCur   = e.allocTemp("Cursor");
  const CellRef fldCur   = e.allocTemp("Cursor");
  const CellRef grpFound = e.allocTemp("Bool");
  const CellRef memFound = e.allocTemp("Bool");
  const CellRef fldFound = e.allocTemp("Bool");

  const CellRef sAcc       = e.allocTemp("Float");
  const CellRef sComp      = e.allocTemp("Float");
  const std::optional<CellRef> aAcc =
      computeGuard ? std::optional{e.allocTemp("Float")} : std::nullopt;
  const std::optional<CellRef> nEffAcc =
      computeGuard ? std::optional{e.allocTemp("Float")} : std::nullopt;
  const CellRef rho        = e.allocTemp("Float");
  const CellRef ellSum     = e.allocTemp("Float");
  const CellRef ellComp    = e.allocTemp("Float");
  const std::optional<CellRef> absEllSum =
      computeGuard ? std::optional{e.allocTemp("Float")} : std::nullopt;
  const CellRef g          = e.allocTemp("Float");
  const CellRef w          = e.allocTemp("Float");
  const CellRef wc         = e.allocTemp("Float");
  const CellRef ell        = e.allocTemp("Float");
  const std::optional<CellRef> absEll =
      computeGuard ? std::optional{e.allocTemp("Float")} : std::nullopt;
  const CellRef ellTotal   = e.allocTemp("Float");
  const CellRef mean       = e.allocTemp("Float");
  const CellRef ne         = e.allocTemp("Float");
  const CellRef term       = e.allocTemp("Float");
  const std::optional<CellRef> meanAbs =
      computeGuard ? std::optional{e.allocTemp("Float")} : std::nullopt;
  const std::optional<CellRef> onePlusAbs =
      computeGuard ? std::optional{e.allocTemp("Float")} : std::nullopt;
  const std::optional<CellRef> aTerm =
      computeGuard ? std::optional{e.allocTemp("Float")} : std::nullopt;

  EpistemicSeq memSeq(e);
  memSeq.add(e.op(OpcodeKind::Link, {memCur, navW}, {fldCur, fldFound}));
  emitJumpIfFalse(e, memSeq, fldFound, refuseInvalidOp);
  memSeq.add(e.op(OpcodeKind::Deref, {fldCur}, {w}));
  memSeq.add(e.op(OpcodeKind::Link, {memCur, navWc}, {fldCur, fldFound}));
  emitJumpIfFalse(e, memSeq, fldFound, refuseInvalidOp);
  memSeq.add(e.op(OpcodeKind::Deref, {fldCur}, {wc}));
  memSeq.append(emitClampLogit(e, w, wc, epsReg, ell, refuseInvalidOp));
  memSeq.append(emitNeumaierStep(e, ellSum, ellComp, ell, refuseNumericOp));
  if (computeGuard) {
    memSeq.add(e.op(OpcodeKind::Abs, {ell}, {*absEll}));
    memSeq.append(
        emitGuardedAdd(e, *absEllSum, *absEll, *absEllSum, refuseNumericOp));
  }
  memSeq.add(e.op(OpcodeKind::Add, {g, cOne}, {g}));
  memSeq.add(e.op(OpcodeKind::Link, {memCur, navNext}, {memCur, memFound}));
  memSeq.add(e.branch(memFound, memSeq.entry()));

  EpistemicSeq grpSeq(e);
  grpSeq.add(e.op(OpcodeKind::Link, {grpCur, navRho}, {fldCur, fldFound}));
  emitJumpIfFalse(e, grpSeq, fldFound, refuseInvalidOp);
  grpSeq.add(e.op(OpcodeKind::Deref, {fldCur}, {rho}));
  grpSeq.append(emitRequireFinite(e, rho, refuseInvalidOp));
  emitRequireCmp(e, grpSeq, OpcodeKind::Gte, rho, cZero, refuseInvalidOp);
  emitRequireCmp(e, grpSeq, OpcodeKind::Lte, rho, cOne, refuseInvalidOp);
  grpSeq.add(e.op(OpcodeKind::Link, {grpCur, navMembers}, {memCur, memFound}));
  emitJumpIfFalse(e, grpSeq, memFound, refuseInvalidOp);
  grpSeq.add(e.op(OpcodeKind::Link, {memCur, navFirst}, {memCur, memFound}));
  emitJumpIfFalse(e, grpSeq, memFound, refuseInvalidOp);
  grpSeq.add(e.copy(cZero, ellSum));
  grpSeq.add(e.copy(cZero, ellComp));
  if (computeGuard) {
    grpSeq.add(e.copy(cZero, *absEllSum));
  }
  grpSeq.add(e.copy(cZero, g));
  grpSeq.append(memSeq.subgraph());
  grpSeq.append(emitGuardedAdd(e, ellSum, ellComp, ellTotal, refuseNumericOp));
  grpSeq.add(e.op(OpcodeKind::Div, {ellTotal, g}, {mean}));
  grpSeq.append(emitNEff(e, g, rho, ne, refuseInvalidOp));
  grpSeq.add(e.op(OpcodeKind::Mul, {ne, mean}, {term}));
  grpSeq.append(emitNeumaierStep(e, sAcc, sComp, term, refuseNumericOp));
  if (computeGuard) {
    grpSeq.add(e.op(OpcodeKind::Div, {*absEllSum, g}, {*meanAbs}));
    grpSeq.add(e.op(OpcodeKind::Add, {cOne, *meanAbs}, {*onePlusAbs}));
    grpSeq.add(e.op(OpcodeKind::Mul, {ne, *onePlusAbs}, {*aTerm}));
    grpSeq.append(emitGuardedAdd(e, *aAcc, *aTerm, *aAcc, refuseNumericOp));
    grpSeq.append(emitGuardedAdd(e, *nEffAcc, ne, *nEffAcc, refuseNumericOp));
  }
  grpSeq.add(e.op(OpcodeKind::Link, {grpCur, navNext}, {grpCur, grpFound}));
  grpSeq.add(e.branch(grpFound, grpSeq.entry()));

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, epsReg, refuseInvalidOp));
  emitRequireCmp(e, seq, OpcodeKind::Gte, epsReg, cEpsMin, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lt, epsReg, cHalf, refuseInvalidOp);
  seq.add(e.copy(cZero, sAcc));
  seq.add(e.copy(cZero, sComp));
  if (computeGuard) {
    seq.add(e.copy(cZero, *aAcc));
    seq.add(e.copy(cZero, *nEffAcc));
  }
  seq.add(e.op(OpcodeKind::Point, {groupsPinReg}, {grpCur}));
  seq.add(e.op(OpcodeKind::Link, {grpCur, navFirst}, {grpCur, grpFound}));
  emitJumpIfFalse(e, seq, grpFound, refuseInvalidOp);
  seq.append(grpSeq.subgraph());
  seq.append(emitGuardedAdd(e, sAcc, sComp, outSReg, refuseNumericOp));
  seq.append(emitSigmoid(e, outSReg, outWReg, outWcReg, refuseInvalidOp));
  if (computeGuard) {
    seq.add(e.copy(*aAcc, outAReg));
    seq.add(e.copy(*nEffAcc, outNeffReg));
  }
  return seq.subgraph();
}

EpistemicSubgraph emitAtLeast(EpistemicOpEmitter &e, CellRef wReg,
                              CellRef wcReg, CellRef thetaReg, CellRef outOkReg,
                              CellRef refuseInvalidOp) {
  const CellRef cZero = e.constFloat("c_zero", 0.0);
  const CellRef cHalf = e.constFloat("c_half", kHalf);
  const CellRef cOne  = e.constFloat("c_one", 1.0);

  const CellRef oneM = e.allocTemp("Float");
  const CellRef cond = e.allocTemp("Bool");

  const CellRef joinNop = e.mintNop();

  EpistemicSeq leHalfArm(e);
  leHalfArm.add(e.op(OpcodeKind::Gte, {wReg, thetaReg}, {outOkReg}));
  leHalfArm.jumpTo(joinNop);

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, wReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, wcReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, thetaReg, refuseInvalidOp));
  emitRequireCmp(e, seq, OpcodeKind::Gte, wReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, wReg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, wcReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, wcReg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, thetaReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, thetaReg, cOne, refuseInvalidOp);

  seq.add(e.op(OpcodeKind::Lte, {thetaReg, cHalf}, {cond}));
  seq.add(e.branch(cond, leHalfArm.entry()));
  seq.add(e.op(OpcodeKind::Sub, {cOne, thetaReg}, {oneM}));
  seq.add(e.op(OpcodeKind::Lte, {wcReg, oneM}, {outOkReg}));
  seq.jumpTo(joinNop);

  return {seq.entry(), joinNop};
}

EpistemicSubgraph emitPoolGuard(EpistemicOpEmitter &e, CellRef wReg,
                                CellRef wcReg, CellRef thetaReg, CellRef aReg,
                                CellRef nEffReg, CellRef hasDecayReg,
                                CellRef outBsReg, CellRef outGuardReg,
                                CellRef outDistReg, CellRef outMarginalReg,
                                CellRef refuseInvalidOp) {
  const CellRef cZero = e.constFloat("c_zero", 0.0);
  const CellRef cOne  = e.constFloat("c_one", 1.0);
  const CellRef cFour = e.constFloat("c_four", kFour);
  const CellRef cP49  = e.constFloat("c_p49", kPow2Neg49);
  const CellRef cP48  = e.constFloat("c_p48", kPow2Neg48);
  const CellRef cDblMax =
      e.constFloat("c_dbl_max", std::numeric_limits<double>::max());
  const CellRef cFalse = e.constBool("c_false", false);

  const CellRef baseBs    = e.allocTemp("Float");
  const CellRef decayTerm = e.allocTemp("Float");
  const CellRef bsPlusP49 = e.allocTemp("Float");
  const CellRef v         = e.allocTemp("Float");
  const CellRef oneMTheta = e.allocTemp("Float");
  const CellRef t         = e.allocTemp("Float");
  const CellRef diffRaw   = e.allocTemp("Float");
  const CellRef diff      = e.allocTemp("Float");
  const CellRef maxScaled = e.allocTemp("Float");
  const CellRef cond      = e.allocTemp("Bool");

  const CellRef bsJoinNop   = e.mintNop();
  const CellRef distJoinNop = e.mintNop();

  EpistemicSeq decayArm(e);
  decayArm.add(e.op(OpcodeKind::Mul, {cP48, nEffReg}, {decayTerm}));
  decayArm.add(e.op(OpcodeKind::Add, {baseBs, decayTerm}, {outBsReg}));
  decayArm.jumpTo(bsJoinNop);

  EpistemicSeq overflowDistArm(e);
  overflowDistArm.add(e.copy(cDblMax, outDistReg));
  overflowDistArm.add(e.copy(cFalse, outMarginalReg));
  overflowDistArm.jumpTo(distJoinNop);

  EpistemicSeq posTArm(e);
  posTArm.add(e.op(OpcodeKind::Sub, {v, t}, {diffRaw}));
  posTArm.add(e.op(OpcodeKind::Abs, {diffRaw}, {diff}));
  posTArm.add(e.op(OpcodeKind::Mul, {cDblMax, t}, {maxScaled}));
  posTArm.add(e.op(OpcodeKind::Gt, {diff, maxScaled}, {cond}));
  posTArm.add(e.branch(cond, overflowDistArm.entry()));
  posTArm.add(e.op(OpcodeKind::Div, {diff, t}, {outDistReg}));
  posTArm.add(
      e.op(OpcodeKind::Lte, {outDistReg, outGuardReg}, {outMarginalReg}));
  posTArm.jumpTo(distJoinNop);

  EpistemicSeq afterBs(e);
  afterBs.add(e.op(OpcodeKind::Add, {outBsReg, cP49}, {bsPlusP49}));
  afterBs.add(e.op(OpcodeKind::Mul, {cFour, bsPlusP49}, {outGuardReg}));
  afterBs.add(e.op(OpcodeKind::Min, {wReg, wcReg}, {v}));
  afterBs.add(e.op(OpcodeKind::Sub, {cOne, thetaReg}, {oneMTheta}));
  afterBs.add(e.op(OpcodeKind::Min, {thetaReg, oneMTheta}, {t}));
  afterBs.add(e.op(OpcodeKind::Gt, {t, cZero}, {cond}));
  afterBs.add(e.branch(cond, posTArm.entry()));
  afterBs.add(e.copy(cZero, outDistReg));
  afterBs.add(e.copy(cFalse, outMarginalReg));
  afterBs.jumpTo(distJoinNop);
  e.spin(bsJoinNop, afterBs.entry());

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, wReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, wcReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, thetaReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, aReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, nEffReg, refuseInvalidOp));
  emitRequireCmp(e, seq, OpcodeKind::Gte, wReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, wReg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, wcReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, wcReg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, thetaReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, thetaReg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, aReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, nEffReg, cZero, refuseInvalidOp);

  seq.add(e.op(OpcodeKind::Mul, {cP49, aReg}, {baseBs}));
  seq.add(e.branch(hasDecayReg, decayArm.entry()));
  seq.add(e.copy(baseBs, outBsReg));
  seq.jumpTo(bsJoinNop);

  return {seq.entry(), distJoinNop};
}

// -- std:epistemic/* Pooling Module Registration ------------------------------

void VortexStdLib::buildEpistemicPoolModule() {
  registerEpistemicRoutine(
      "sum", [](EpistemicOpEmitter &e, CellRef /*refuseInvalidOp*/,
                CellRef refuseNumericOp,
                std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef x     = e.addArg("x", "PinnedRef", std::int64_t{0}, "x");
        const CellRef sum   = e.addResult("sum", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, sum);
        return emitSumC(e, x, sum, refuseNumericOp);
      });

  registerEpistemicRoutine(
      "n_eff", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                  CellRef /*refuseNumericOp*/,
                  std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef g     = e.addArg("g", "Float", 1.0);
        const CellRef rho   = e.addArg("rho", "Float", 0.0);
        const CellRef nEff  = e.addResult("n_eff", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, nEff);
        return emitNEff(e, g, rho, nEff, refuseInvalidOp);
      });

  registerEpistemicRoutine(
      "pool", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                 CellRef refuseNumericOp,
                 std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef groups =
            e.addArg("groups", "PinnedRef", std::int64_t{0}, "groups");
        const CellRef eps   = e.addArg("eps", "Float", 1.0e-6);
        const CellRef s     = e.addResult("s", "Float");
        const CellRef w     = e.addResult("W", "Float");
        const CellRef wc    = e.addResult("one_minus_W", "Float");
        const CellRef a     = e.addResult("A", "Float");
        const CellRef nEff  = e.addResult("n_eff", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, s);
        defaults.emplace_back(cZero, w);
        defaults.emplace_back(cZero, wc);
        defaults.emplace_back(cZero, a);
        defaults.emplace_back(cZero, nEff);
        return emitPool(e, groups, eps, /*computeGuard=*/true, s, w, wc, a,
                        nEff, refuseInvalidOp, refuseNumericOp);
      });

  registerEpistemicRoutine(
      "at_least", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                     CellRef /*refuseNumericOp*/,
                     std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef w      = e.addArg("w", "Float", 0.5);
        const CellRef wc     = e.addArg("one_minus_w", "Float", 0.5);
        const CellRef theta  = e.addArg("theta", "Float", 0.5);
        const CellRef ok     = e.addResult("ok", "Bool");
        const CellRef cFalse = e.constBool("c_false", false);
        defaults.emplace_back(cFalse, ok);
        return emitAtLeast(e, w, wc, theta, ok, refuseInvalidOp);
      });

  registerEpistemicRoutine(
      "pool_guard", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                       CellRef /*refuseNumericOp*/,
                       std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef w        = e.addArg("w", "Float", 0.5);
        const CellRef wc       = e.addArg("one_minus_w", "Float", 0.5);
        const CellRef theta    = e.addArg("theta", "Float", 0.5);
        const CellRef a        = e.addArg("A", "Float", 0.0);
        const CellRef nEff     = e.addArg("n_eff", "Float", 0.0);
        const CellRef hasDecay = e.addArg("has_decay", "Bool", false);
        const CellRef bs       = e.addResult("b_s", "Float");
        const CellRef guard    = e.addResult("guard", "Float");
        const CellRef dist     = e.addResult("distance", "Float");
        const CellRef marginal = e.addResult("marginal", "Bool");
        const CellRef cZero    = e.constFloat("c_zero", 0.0);
        const CellRef cFalse   = e.constBool("c_false", false);
        defaults.emplace_back(cZero, bs);
        defaults.emplace_back(cZero, guard);
        defaults.emplace_back(cZero, dist);
        defaults.emplace_back(cFalse, marginal);
        return emitPoolGuard(e, w, wc, theta, a, nEff, hasDecay, bs, guard,
                             dist, marginal, refuseInvalidOp);
      });
}

} // namespace zigzag::vortex
