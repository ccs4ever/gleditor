/**
 * @file vortex_stdlib_epistemic_score.cpp
 * @brief P19 I4-2 pure-opcode epistemic scoring routines (`std:epistemic`)
 * and `VortexStdLib::callEpistemic*` ScopedEvaluate harness.
 *
 * Compiled with `-ffp-contract=off` (`I4-D1` §5.1). All arithmetic executes as
 * pure Vortex VM opcodes inside `ScopedEvaluate` (`I4-D2` §6.2).
 */
#include "common/xanadu/vortex/epistemic_op_emitter.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

static_assert(FLT_EVAL_METHOD == 0,
              "I4-D1 requires IEEE binary64 without excess precision");

namespace zigzag::vortex {

namespace {

constexpr double kLn2         = 0.6931471805599453;
constexpr double kShrinkCMax  = 1.0e6;
constexpr double kClampEpsMin = 1.0e-300;
constexpr double kHalf        = 0.5;
constexpr double kDecay1100   = 1100.0;
constexpr double kDecay1200   = 1200.0;

constexpr double invFactorial(int k) noexcept {
  double f = 1.0;
  for (int i = 2; i <= k; ++i) {
    f *= static_cast<double>(i);
  }
  return 1.0 / f;
}

std::map<std::string, CellRef> readRecordFields(const VortexCore &core,
                                                CellRef root) {
  std::map<std::string, CellRef> out;
  auto field = core.readLink(root, core.dims().vars, DimVector::POS);
  while (field) {
    const auto label = core.arena().textOf(*field);
    if (!label.empty()) {
      if (const auto val =
              core.readLink(*field, core.dims().values, DimVector::POS)) {
        out.emplace(label, *val);
      }
    }
    field = core.readLink(*field, core.dims().vars, DimVector::POS);
  }
  return out;
}

struct ScopePinGuard {
  VortexCore &core;
  CellRef pinArgs{noCell};
  CellRef pinRoot{noCell};
  bool hasRoot{false};
  bool armed{false};

  ~ScopePinGuard() {
    if (!armed) return;
    auto &arena        = core.arena();
    const auto dimPin  = core.dims().pinningCursors;
    const auto dimLink = core.dims().cache;
    const auto prev    = arena.linked(pinArgs, dimPin, DimVector::NEG);
    const CellRef last = hasRoot ? pinRoot : pinArgs;
    const auto next    = arena.linked(last, dimPin, DimVector::POS);
    if (prev) {
      zigzag::expectWritten(arena.link(*prev, dimPin, DimVector::POS, next));
    }
    if (hasRoot) {
      zigzag::expectWritten(
          arena.link(pinRoot, dimLink, DimVector::POS, std::nullopt));
      zigzag::expectWritten(
          arena.link(pinArgs, dimPin, DimVector::POS, std::nullopt));
      if (next) {
        zigzag::expectWritten(
            arena.link(pinRoot, dimPin, DimVector::POS, std::nullopt));
      }
    } else if (next) {
      zigzag::expectWritten(
          arena.link(pinArgs, dimPin, DimVector::POS, std::nullopt));
    }
    zigzag::expectWritten(
        arena.link(pinArgs, dimLink, DimVector::POS, std::nullopt));
  }
};

struct ScopeLimitsGuard {
  VortexVM &vm;
  std::optional<ScopedEvaluationLimits> prior;
  bool armed{false};

  ~ScopeLimitsGuard() {
    if (!armed) return;
    if (prior) {
      std::ignore = vm.setScopedEvaluationLimits(*prior);
    } else {
      std::ignore = vm.revokeScopedEvaluationLimits();
    }
  }
};

} // namespace

// -- I4-2 Pure-Opcode Emitters ------------------------------------------------

void emitJumpIfFalse(EpistemicOpEmitter &e, EpistemicSeq &seq, CellRef condReg,
                     CellRef targetOp) {
  const CellRef inv = e.allocTemp("Bool");
  seq.add(e.op(OpcodeKind::Not, {condReg}, {inv}));
  seq.add(e.branch(inv, targetOp));
}

void emitRequireCmp(EpistemicOpEmitter &e, EpistemicSeq &seq, OpcodeKind cmp,
                    CellRef lhs, CellRef rhs, CellRef refuseOp) {
  const CellRef ok = e.allocTemp("Bool");
  seq.add(e.op(cmp, {lhs, rhs}, {ok}));
  emitJumpIfFalse(e, seq, ok, refuseOp);
}

EpistemicSubgraph emitFiniteCheck(EpistemicOpEmitter &e, CellRef valReg,
                                  CellRef outBoolReg) {
  const CellRef cMax =
      e.constFloat("c_dbl_max", std::numeric_limits<double>::max());
  const CellRef cNegMax =
      e.constFloat("c_neg_dbl_max", -std::numeric_limits<double>::max());
  const CellRef bHi = e.allocTemp("Bool");
  const CellRef bLo = e.allocTemp("Bool");

  EpistemicSeq seq(e);
  seq.add(e.op(OpcodeKind::Lte, {valReg, cMax}, {bHi}));
  seq.add(e.op(OpcodeKind::Gte, {valReg, cNegMax}, {bLo}));
  seq.add(e.op(OpcodeKind::And, {bHi, bLo}, {outBoolReg}));
  return seq.subgraph();
}

EpistemicSubgraph emitRequireFinite(EpistemicOpEmitter &e, CellRef valReg,
                                    CellRef refuseOp) {
  const CellRef ok = e.allocTemp("Bool");
  EpistemicSeq seq(e);
  seq.append(emitFiniteCheck(e, valReg, ok));
  emitJumpIfFalse(e, seq, ok, refuseOp);
  return seq.subgraph();
}

EpistemicSubgraph emitExpm1Series(EpistemicOpEmitter &e, CellRef yReg,
                                  CellRef outReg) {
  CellRef cInvf[19]{};
  cInvf[1] = e.constFloat("c_one", 1.0);
  for (int k = 2; k <= 18; ++k) {
    cInvf[k] = e.constFloat("c_invf_" + std::to_string(k), invFactorial(k));
  }

  const CellRef acc = e.allocTemp("Float");
  const CellRef tmp = e.allocTemp("Float");

  EpistemicSeq seq(e);
  seq.add(e.copy(cInvf[18], acc));
  for (int k = 17; k >= 1; --k) {
    seq.add(e.op(OpcodeKind::Mul, {yReg, acc}, {tmp}));
    seq.add(e.op(OpcodeKind::Add, {cInvf[k], tmp}, {acc}));
  }
  seq.add(e.op(OpcodeKind::Mul, {yReg, acc}, {outReg}));
  return seq.subgraph();
}

EpistemicSubgraph emitBetaPair(EpistemicOpEmitter &e, CellRef alphaReg,
                               CellRef betaReg, CellRef outPReg,
                               CellRef outQReg, CellRef refuseInvalidOp) {
  const CellRef cZero       = e.constFloat("c_zero", 0.0);
  const CellRef cHalf       = e.constFloat("c_half", kHalf);
  const CellRef cDblMaxHalf = e.constFloat(
      "c_dbl_max_half", std::numeric_limits<double>::max() * kHalf);

  const CellRef ha = e.allocTemp("Float");
  const CellRef hb = e.allocTemp("Float");
  const CellRef hs = e.allocTemp("Float");
  const CellRef s  = e.allocTemp("Float");

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, alphaReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, betaReg, refuseInvalidOp));
  emitRequireCmp(e, seq, OpcodeKind::Gt, alphaReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gt, betaReg, cZero, refuseInvalidOp);

  // Non-trapping sum overflow check: fl(alpha + beta) is finite iff
  // fl(fl(alpha*0.5) + fl(beta*0.5)) <= DBL_MAX * 0.5.
  seq.add(e.op(OpcodeKind::Mul, {alphaReg, cHalf}, {ha}));
  seq.add(e.op(OpcodeKind::Mul, {betaReg, cHalf}, {hb}));
  seq.add(e.op(OpcodeKind::Add, {ha, hb}, {hs}));
  emitRequireCmp(e, seq, OpcodeKind::Lte, hs, cDblMaxHalf, refuseInvalidOp);

  seq.add(e.op(OpcodeKind::Add, {alphaReg, betaReg}, {s}));
  seq.add(e.op(OpcodeKind::Div, {alphaReg, s}, {outPReg}));
  seq.add(e.op(OpcodeKind::Div, {betaReg, s}, {outQReg}));
  return seq.subgraph();
}

EpistemicSubgraph emitBetaVar(EpistemicOpEmitter &e, CellRef alphaReg,
                              CellRef betaReg, CellRef outVReg,
                              CellRef refuseInvalidOp) {
  const CellRef cOne = e.constFloat("c_one", 1.0);
  const CellRef p    = e.allocTemp("Float");
  const CellRef q    = e.allocTemp("Float");
  const CellRef s    = e.allocTemp("Float");
  const CellRef sp1  = e.allocTemp("Float");
  const CellRef pq   = e.allocTemp("Float");

  EpistemicSeq seq(e);
  seq.append(emitBetaPair(e, alphaReg, betaReg, p, q, refuseInvalidOp));
  seq.add(e.op(OpcodeKind::Add, {alphaReg, betaReg}, {s}));
  seq.add(e.op(OpcodeKind::Add, {s, cOne}, {sp1}));
  seq.add(e.op(OpcodeKind::Mul, {p, q}, {pq}));
  seq.add(e.op(OpcodeKind::Div, {pq, sp1}, {outVReg}));
  return seq.subgraph();
}

EpistemicSubgraph emitShrink(EpistemicOpEmitter &e, CellRef alphaReg,
                             CellRef betaReg, CellRef cReg, CellRef outPReg,
                             CellRef outQReg, CellRef refuseInvalidOp) {
  const CellRef cZero = e.constFloat("c_zero", 0.0);
  const CellRef cHalf = e.constFloat("c_half", kHalf);
  const CellRef cOne  = e.constFloat("c_one", 1.0);
  const CellRef cMax  = e.constFloat("c_c_max", kShrinkCMax);

  const CellRef pMu   = e.allocTemp("Float");
  const CellRef qMu   = e.allocTemp("Float");
  const CellRef s     = e.allocTemp("Float");
  const CellRef sp1   = e.allocTemp("Float");
  const CellRef pq    = e.allocTemp("Float");
  const CellRef v     = e.allocTemp("Float");
  const CellRef sv    = e.allocTemp("Float");
  const CellRef t     = e.allocTemp("Float");
  const CellRef dd    = e.allocTemp("Float");
  const CellRef twoT  = e.allocTemp("Float");
  const CellRef negDd = e.allocTemp("Float");
  const CellRef cond  = e.allocTemp("Bool");

  const CellRef joinNop = e.mintNop();

  EpistemicSeq posArm(e);
  posArm.add(e.op(OpcodeKind::Sub, {pMu, t}, {outPReg}));
  posArm.add(e.op(OpcodeKind::Add, {qMu, t}, {outQReg}));
  posArm.jumpTo(joinNop);

  EpistemicSeq negArm(e);
  negArm.add(e.op(OpcodeKind::Add, {pMu, t}, {outPReg}));
  negArm.add(e.op(OpcodeKind::Sub, {qMu, t}, {outQReg}));
  negArm.jumpTo(joinNop);

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, cReg, refuseInvalidOp));
  emitRequireCmp(e, seq, OpcodeKind::Gte, cReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, cReg, cMax, refuseInvalidOp);
  seq.append(emitBetaPair(e, alphaReg, betaReg, pMu, qMu, refuseInvalidOp));
  seq.add(e.op(OpcodeKind::Add, {alphaReg, betaReg}, {s}));
  seq.add(e.op(OpcodeKind::Add, {s, cOne}, {sp1}));
  seq.add(e.op(OpcodeKind::Mul, {pMu, qMu}, {pq}));
  seq.add(e.op(OpcodeKind::Div, {pq, sp1}, {v}));
  seq.add(e.op(OpcodeKind::Sqrt, {v}, {sv}));
  seq.add(e.op(OpcodeKind::Mul, {cReg, sv}, {t}));
  seq.add(e.op(OpcodeKind::Sub, {pMu, qMu}, {dd}));
  seq.add(e.op(OpcodeKind::Add, {t, t}, {twoT}));
  seq.add(e.op(OpcodeKind::Neg, {dd}, {negDd}));

  seq.add(e.op(OpcodeKind::Gt, {dd, twoT}, {cond}));
  seq.add(e.branch(cond, posArm.entry()));
  seq.add(e.op(OpcodeKind::Gt, {negDd, twoT}, {cond}));
  seq.add(e.branch(cond, negArm.entry()));
  seq.add(e.copy(cHalf, outPReg));
  seq.add(e.copy(cHalf, outQReg));
  seq.jumpTo(joinNop);

  return {seq.entry(), joinNop};
}

EpistemicSubgraph emitDecay(EpistemicOpEmitter &e, CellRef p0Reg, CellRef q0Reg,
                            CellRef ageReg, CellRef tauReg, CellRef outPReg,
                            CellRef outQReg, CellRef refuseInvalidOp) {
  const CellRef cZero      = e.constFloat("c_zero", 0.0);
  const CellRef cHalf      = e.constFloat("c_half", kHalf);
  const CellRef cOne       = e.constFloat("c_one", 1.0);
  const CellRef c1100      = e.constFloat("c_1100", kDecay1100);
  const CellRef c1200      = e.constFloat("c_1200", kDecay1200);
  const CellRef cTauThresh = e.constFloat(
      "c_tau_thresh", std::numeric_limits<double>::max() / kDecay1200);
  const CellRef cLn2 = e.constFloat("c_ln2", kLn2);

  const CellRef limit = e.allocTemp("Float");
  const CellRef hl    = e.allocTemp("Float");
  const CellRef x     = e.allocTemp("Float");
  const CellRef nx    = e.allocTemp("Float");
  const CellRef em    = e.allocTemp("Float");
  const CellRef nem   = e.allocTemp("Float");
  const CellRef eVal  = e.allocTemp("Float");
  const CellRef oneMe = e.allocTemp("Float");
  const CellRef h     = e.allocTemp("Float");
  const CellRef ep    = e.allocTemp("Float");
  const CellRef eq    = e.allocTemp("Float");
  const CellRef cond  = e.allocTemp("Bool");

  const CellRef joinNop = e.mintNop();

  EpistemicSeq retHalf(e);
  retHalf.add(e.copy(cHalf, outPReg));
  retHalf.add(e.copy(cHalf, outQReg));
  retHalf.jumpTo(joinNop);

  EpistemicSeq combineArm(e);
  combineArm.add(e.op(OpcodeKind::Mul, {eVal, p0Reg}, {ep}));
  combineArm.add(e.op(OpcodeKind::Add, {ep, h}, {outPReg}));
  combineArm.add(e.op(OpcodeKind::Mul, {eVal, q0Reg}, {eq}));
  combineArm.add(e.op(OpcodeKind::Add, {eq, h}, {outQReg}));
  combineArm.jumpTo(joinNop);

  EpistemicSeq seriesArm(e);
  seriesArm.append(emitExpm1Series(e, nx, em));
  seriesArm.add(e.op(OpcodeKind::Add, {cOne, em}, {eVal}));
  seriesArm.add(e.op(OpcodeKind::Neg, {em}, {nem}));
  seriesArm.add(e.op(OpcodeKind::Mul, {cHalf, nem}, {h}));
  seriesArm.jumpTo(combineArm.entry());

  EpistemicSeq doDiv(e);
  doDiv.add(e.op(OpcodeKind::Div, {ageReg, tauReg}, {hl}));
  doDiv.add(e.op(OpcodeKind::Gt, {hl, c1100}, {cond}));
  doDiv.add(e.branch(cond, retHalf.entry()));
  doDiv.add(e.op(OpcodeKind::Mul, {hl, cLn2}, {x}));
  doDiv.add(e.op(OpcodeKind::Neg, {x}, {nx}));
  doDiv.add(e.op(OpcodeKind::Lt, {x, cHalf}, {cond}));
  doDiv.add(e.branch(cond, seriesArm.entry()));
  doDiv.add(e.op(OpcodeKind::Exp, {nx}, {eVal}));
  doDiv.add(e.op(OpcodeKind::Sub, {cOne, eVal}, {oneMe}));
  doDiv.add(e.op(OpcodeKind::Mul, {cHalf, oneMe}, {h}));
  doDiv.jumpTo(combineArm.entry());

  EpistemicSeq checkScaled(e);
  checkScaled.add(e.op(OpcodeKind::Mul, {c1200, tauReg}, {limit}));
  checkScaled.add(e.op(OpcodeKind::Gt, {ageReg, limit}, {cond}));
  checkScaled.add(e.branch(cond, retHalf.entry()));
  checkScaled.jumpTo(doDiv.entry());

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, p0Reg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, q0Reg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, ageReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, tauReg, refuseInvalidOp));
  emitRequireCmp(e, seq, OpcodeKind::Gte, p0Reg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, p0Reg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, q0Reg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, q0Reg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, ageReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gt, tauReg, cZero, refuseInvalidOp);

  // Pre-Div overflow guard (`hl_inf`): avoid Div producing +inf in stepScope.
  seq.add(e.op(OpcodeKind::Lte, {tauReg, cTauThresh}, {cond}));
  seq.add(e.branch(cond, checkScaled.entry()));
  seq.jumpTo(doDiv.entry());

  return {seq.entry(), joinNop};
}

EpistemicSubgraph emitClampLogit(EpistemicOpEmitter &e, CellRef pReg,
                                 CellRef qReg, CellRef epsReg,
                                 CellRef outEllReg, CellRef refuseInvalidOp) {
  const CellRef cZero   = e.constFloat("c_zero", 0.0);
  const CellRef cHalf   = e.constFloat("c_half", kHalf);
  const CellRef cOne    = e.constFloat("c_one", 1.0);
  const CellRef cEpsMin = e.constFloat("c_eps_min", kClampEpsMin);

  const CellRef oneM  = e.allocTemp("Float");
  const CellRef cp    = e.allocTemp("Float");
  const CellRef cq    = e.allocTemp("Float");
  const CellRef ratio = e.allocTemp("Float");
  const CellRef cond  = e.allocTemp("Bool");

  EpistemicSeq ratioSeq(e);
  ratioSeq.add(e.op(OpcodeKind::Div, {cp, cq}, {ratio}));
  ratioSeq.add(e.op(OpcodeKind::Ln, {ratio}, {outEllReg}));

  EpistemicSeq lowArm(e);
  lowArm.add(e.copy(epsReg, cp));
  lowArm.add(e.copy(oneM, cq));
  lowArm.jumpTo(ratioSeq.entry());

  EpistemicSeq highArm(e);
  highArm.add(e.copy(oneM, cp));
  highArm.add(e.copy(epsReg, cq));
  highArm.jumpTo(ratioSeq.entry());

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, pReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, qReg, refuseInvalidOp));
  seq.append(emitRequireFinite(e, epsReg, refuseInvalidOp));
  emitRequireCmp(e, seq, OpcodeKind::Gte, pReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, pReg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, qReg, cZero, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lte, qReg, cOne, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Gte, epsReg, cEpsMin, refuseInvalidOp);
  emitRequireCmp(e, seq, OpcodeKind::Lt, epsReg, cHalf, refuseInvalidOp);

  seq.add(e.op(OpcodeKind::Sub, {cOne, epsReg}, {oneM}));
  seq.add(e.op(OpcodeKind::Lt, {pReg, epsReg}, {cond}));
  seq.add(e.branch(cond, lowArm.entry()));
  seq.add(e.op(OpcodeKind::Lt, {qReg, epsReg}, {cond}));
  seq.add(e.branch(cond, highArm.entry()));
  seq.add(e.copy(pReg, cp));
  seq.add(e.copy(qReg, cq));
  seq.jumpTo(ratioSeq.entry());

  return {seq.entry(), ratioSeq.tail()};
}

EpistemicSubgraph emitSigmoid(EpistemicOpEmitter &e, CellRef sReg,
                              CellRef outWReg, CellRef outWcReg,
                              CellRef refuseInvalidOp) {
  const CellRef cZero = e.constFloat("c_zero", 0.0);
  const CellRef cOne  = e.constFloat("c_one", 1.0);

  const CellRef absS    = e.allocTemp("Float");
  const CellRef negAbsS = e.allocTemp("Float");
  const CellRef eVal    = e.allocTemp("Float");
  const CellRef den     = e.allocTemp("Float");
  const CellRef big     = e.allocTemp("Float");
  const CellRef small   = e.allocTemp("Float");
  const CellRef cond    = e.allocTemp("Bool");

  const CellRef joinNop = e.mintNop();

  EpistemicSeq posArm(e);
  posArm.add(e.copy(big, outWReg));
  posArm.add(e.copy(small, outWcReg));
  posArm.jumpTo(joinNop);

  EpistemicSeq seq(e);
  seq.append(emitRequireFinite(e, sReg, refuseInvalidOp));
  seq.add(e.op(OpcodeKind::Abs, {sReg}, {absS}));
  seq.add(e.op(OpcodeKind::Neg, {absS}, {negAbsS}));
  seq.add(e.op(OpcodeKind::Exp, {negAbsS}, {eVal}));
  seq.add(e.op(OpcodeKind::Add, {cOne, eVal}, {den}));
  seq.add(e.op(OpcodeKind::Div, {cOne, den}, {big}));
  seq.add(e.op(OpcodeKind::Div, {eVal, den}, {small}));
  seq.add(e.op(OpcodeKind::Gte, {sReg, cZero}, {cond}));
  seq.add(e.branch(cond, posArm.entry()));
  seq.add(e.copy(small, outWReg));
  seq.add(e.copy(big, outWcReg));
  seq.jumpTo(joinNop);

  return {seq.entry(), joinNop};
}

// -- std:epistemic/* Module Registration & Execution Harness ------------------

void VortexStdLib::bootstrapEpistemic() {
  if (epistemicBootstrapped_) {
    return;
  }
  epistemicBootstrapped_ = true;
  buildEpistemicScoreModule();
  buildEpistemicPoolModule();
}

void VortexStdLib::registerEpistemicRoutine(
    std::string_view name, const EpistemicBodyBuilder &buildBody) {
  EpistemicOpEmitter e(core_, vm_);
  const CellRef statusReg = e.addResult("status", "Str", std::nullopt, 64);
  const CellRef sOk       = e.constStr("s_ok", "ok");
  const CellRef sRefuseInvalid =
      e.constStr("s_refuse_invalid", "refuse_InvalidEpistemicState");
  const CellRef sRefuseNumeric =
      e.constStr("s_refuse_numeric", "refuse_EpistemicNumericFault");

  const CellRef opCompletion = e.mintNop();

  std::vector<std::pair<CellRef, CellRef>> refuseDefaults;
  EpistemicSeq refuseInvalidSeq(e);
  refuseInvalidSeq.add(e.copy(sRefuseInvalid, statusReg));
  const CellRef refuseInvalidEntry = refuseInvalidSeq.entry();

  EpistemicSeq refuseNumericSeq(e);
  refuseNumericSeq.add(e.copy(sRefuseNumeric, statusReg));
  const CellRef refuseNumericEntry = refuseNumericSeq.entry();

  const EpistemicSubgraph body =
      buildBody(e, refuseInvalidEntry, refuseNumericEntry, refuseDefaults);
  for (const auto &[defVal, dstReg] : refuseDefaults) {
    refuseInvalidSeq.add(e.copy(defVal, dstReg));
    refuseNumericSeq.add(e.copy(defVal, dstReg));
  }
  refuseInvalidSeq.jumpTo(opCompletion);
  refuseNumericSeq.jumpTo(opCompletion);

  EpistemicSeq okSeq(e);
  okSeq.append(body);
  okSeq.add(e.copy(sOk, statusReg));
  okSeq.jumpTo(opCompletion);

  auto built             = e.buildDescriptor();
  const CellRef frameReg = e.mintHandle(core_.arena().makeCell());

  const CellRef destResetName = e.internCell("outcome");
  zigzag::expectWritten(core_.arena().link(destResetName, core_.dims().values,
                                           DimVector::POS,
                                           e.internCell("Empty")));
  const CellRef dest = e.internCell("Destination");
  zigzag::expectWritten(core_.arena().link(dest, core_.dims().vars,
                                           DimVector::POS, destResetName));

  const CellRef invokeOp = vm_.mintOpcode(OpcodeKind::ScopedEvaluate,
                                          "#EPISTEMIC_" + std::string(name));
  auto attachRawWing     = [&](DimVector side,
                           std::initializer_list<CellRef> regs) {
    CellRef tail = invokeOp;
    bool first   = true;
    for (const CellRef reg : regs) {
      const CellRef slot = e.mintHandle(reg);
      zigzag::expectWritten(core_.arena().link(
          tail, first ? core_.dims().grab : core_.dims().step,
          first ? side : DimVector::POS, slot));
      tail  = slot;
      first = false;
    }
  };
  attachRawWing(DimVector::POS, {okSeq.entry(), opCompletion, built.argsRecord,
                                 built.descriptor, frameReg});
  attachRawWing(DimVector::NEG, {dest});

  const CellRef haltOp = vm_.mintOpcode(OpcodeKind::Halt);
  e.spin(invokeOp, haltOp);

  const CellRef pinArgs = core_.arena().makeCell();
  const CellRef pinRoot = core_.arena().makeCell();
  zigzag::expectWritten(core_.arena().link(pinArgs, core_.dims().name,
                                           DimVector::POS,
                                           e.internCell("epistemic.args")));
  zigzag::expectWritten(core_.arena().link(pinRoot, core_.dims().name,
                                           DimVector::POS,
                                           e.internCell("epistemic.root")));

  epistemicHarnesses_.emplace(
      invokeOp, EpistemicHarness{
                    .invokeOp         = invokeOp,
                    .argsRecord       = built.argsRecord,
                    .destRecord       = dest,
                    .destResetName    = destResetName,
                    .pinArgs          = pinArgs,
                    .pinRoot          = pinRoot,
                    .userArgCells     = std::move(built.userArgCells),
                    .userArgKinds     = std::move(built.userArgKinds),
                    .resultFieldOrder = std::move(built.resultFieldOrder),
                });
  epistemicRoutines_.emplace("std:epistemic/" + std::string(name), invokeOp);
}

void VortexStdLib::buildEpistemicScoreModule() {
  // `std:epistemic/finite` is a schema-guarded helper: non-finite Float
  // arguments are rejected at `ScopeCodec`/`callEpistemicEx` entry, while
  // `emitFiniteCheck` checks computed intermediates inline without trapping.
  registerEpistemicRoutine(
      "finite", [](EpistemicOpEmitter &e, CellRef /*refuseInvalidOp*/,
                   CellRef /*refuseNumericOp*/,
                   std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef x  = e.addArg("x", "Float", 0.0);
        const CellRef ok = e.addResult("ok", "Bool");
        const CellRef f  = e.constBool("c_false", false);
        defaults.emplace_back(f, ok);
        return emitFiniteCheck(e, x, ok);
      });

  registerEpistemicRoutine(
      "expm1_series", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                         CellRef /*refuseNumericOp*/,
                         std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef y     = e.addArg("y", "Float", 0.0);
        const CellRef out   = e.addResult("expm1", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, out);
        EpistemicSeq seq(e);
        seq.append(emitRequireFinite(e, y, refuseInvalidOp));
        seq.append(emitExpm1Series(e, y, out));
        return seq.subgraph();
      });

  registerEpistemicRoutine(
      "beta_mean", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                      CellRef /*refuseNumericOp*/,
                      std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef alpha = e.addArg("alpha", "Float", 1.0);
        const CellRef beta  = e.addArg("beta", "Float", 1.0);
        const CellRef mu    = e.addResult("mu", "Float");
        const CellRef q     = e.addResult("one_minus_mu", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, mu);
        defaults.emplace_back(cZero, q);
        return emitBetaPair(e, alpha, beta, mu, q, refuseInvalidOp);
      });

  registerEpistemicRoutine(
      "beta_var", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                     CellRef /*refuseNumericOp*/,
                     std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef alpha = e.addArg("alpha", "Float", 1.0);
        const CellRef beta  = e.addArg("beta", "Float", 1.0);
        const CellRef v     = e.addResult("v", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, v);
        return emitBetaVar(e, alpha, beta, v, refuseInvalidOp);
      });

  registerEpistemicRoutine(
      "shrink", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                   CellRef /*refuseNumericOp*/,
                   std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef alpha = e.addArg("alpha", "Float", 1.0);
        const CellRef beta  = e.addArg("beta", "Float", 1.0);
        const CellRef c     = e.addArg("c", "Float", 1.0);
        const CellRef w     = e.addResult("w", "Float");
        const CellRef wc    = e.addResult("one_minus_w", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, w);
        defaults.emplace_back(cZero, wc);
        return emitShrink(e, alpha, beta, c, w, wc, refuseInvalidOp);
      });

  registerEpistemicRoutine(
      "decay", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                  CellRef /*refuseNumericOp*/,
                  std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef w0    = e.addArg("w0", "Float", 0.5);
        const CellRef wc0   = e.addArg("one_minus_w0", "Float", 0.5);
        const CellRef age   = e.addArg("age", "Float", 0.0);
        const CellRef tau   = e.addArg("tau", "Float", 1.0);
        const CellRef w     = e.addResult("w", "Float");
        const CellRef wc    = e.addResult("one_minus_w", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, w);
        defaults.emplace_back(cZero, wc);
        return emitDecay(e, w0, wc0, age, tau, w, wc, refuseInvalidOp);
      });

  registerEpistemicRoutine(
      "clamp_logit", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                        CellRef /*refuseNumericOp*/,
                        std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef w     = e.addArg("w", "Float", 0.5);
        const CellRef wc    = e.addArg("one_minus_w", "Float", 0.5);
        const CellRef eps   = e.addArg("eps", "Float", 1.0e-6);
        const CellRef ell   = e.addResult("ell", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, ell);
        return emitClampLogit(e, w, wc, eps, ell, refuseInvalidOp);
      });

  registerEpistemicRoutine(
      "sigmoid", [](EpistemicOpEmitter &e, CellRef refuseInvalidOp,
                    CellRef /*refuseNumericOp*/,
                    std::vector<std::pair<CellRef, CellRef>> &defaults) {
        const CellRef s     = e.addArg("s", "Float", 0.0);
        const CellRef w     = e.addResult("W", "Float");
        const CellRef wc    = e.addResult("one_minus_W", "Float");
        const CellRef cZero = e.constFloat("c_zero", 0.0);
        defaults.emplace_back(cZero, w);
        defaults.emplace_back(cZero, wc);
        return emitSigmoid(e, s, w, wc, refuseInvalidOp);
      });
}

EpistemicCallResult VortexStdLib::callEpistemicEx(
    std::string_view path, const std::vector<CellValue> &args,
    const std::size_t maxCycles, const std::optional<CellRef> pinnedRoot) {
  if (vm_.hasActiveGuards() || vm_.hasActiveFrames()) {
    return EpistemicCallResult{
        .ok            = false,
        .status        = "ScopedRefusal:InvalidGraph",
        .scopedRefusal = ScopedRefusal::InvalidGraph,
    };
  }
  const auto routine = epistemicRoutines_.find(std::string(path));
  if (routine == epistemicRoutines_.end()) {
    return EpistemicCallResult{.ok = false, .status = "UnknownRoutine"};
  }
  const auto it = epistemicHarnesses_.find(routine->second);
  if (it == epistemicHarnesses_.end()) {
    return EpistemicCallResult{.ok = false, .status = "UnknownRoutine"};
  }
  const EpistemicHarness &h = it->second;
  if (args.size() != h.userArgCells.size()) {
    return EpistemicCallResult{
        .ok            = false,
        .status        = "ScopedRefusal:InvalidOperands",
        .scopedRefusal = ScopedRefusal::InvalidOperands,
    };
  }

  for (std::size_t i = 0; i < args.size(); ++i) {
    const auto &kind = h.userArgKinds[i];
    if (kind == "Float") {
      const auto *d = std::get_if<double>(&args[i]);
      if (!d) {
        return EpistemicCallResult{
            .ok            = false,
            .status        = "ScopedRefusal:TypeMismatch",
            .scopedRefusal = ScopedRefusal::TypeMismatch,
        };
      }
      if (!std::isfinite(*d)) {
        return EpistemicCallResult{
            .ok     = false,
            .status = "refuse_InvalidEpistemicState",
        };
      }
      if (!core_.writeValue(h.userArgCells[i], 0, std::nullopt, *d)) {
        return EpistemicCallResult{
            .ok            = false,
            .status        = "ScopedRefusal:InvalidOperands",
            .scopedRefusal = ScopedRefusal::InvalidOperands,
        };
      }
    } else if (kind == "PinnedRef") {
      if (!pinnedRoot || !core_.arena().contains(*pinnedRoot)) {
        return EpistemicCallResult{
            .ok            = false,
            .status        = "ScopedRefusal:TypeMismatch",
            .scopedRefusal = ScopedRefusal::TypeMismatch,
        };
      }
      zigzag::expectWritten(core_.arena().setValueBits(
          h.userArgCells[i], xanadu::ValueKind::OpHandle, *pinnedRoot));
    } else {
      if (!core_.writeValue(h.userArgCells[i], 0, std::nullopt, args[i])) {
        return EpistemicCallResult{
            .ok            = false,
            .status        = "ScopedRefusal:TypeMismatch",
            .scopedRefusal = ScopedRefusal::TypeMismatch,
        };
      }
    }
  }

  const auto &grant               = stdLimits_;
  const std::size_t traversalWork = std::max<std::size_t>(
      grant.epistemicMinTraversalWork, maxCycles * grant.epistemicWorkPerCycle);
  const std::size_t byteLimit = std::max<std::size_t>(
      grant.epistemicMinBytes, maxCycles * grant.epistemicWorkPerCycle);
  const ScopedEvaluationLimits callLimits{
      traversalWork,
      byteLimit,
      grant.epistemicMaxScopeDepth,
      grant.epistemicMaxFields,
      maxCycles,
      grant.epistemicMaxNestedScopes,
  };
  ScopeLimitsGuard limitsGuard{vm_, vm_.scopedEvaluationLimits(), false};
  if (!vm_.setScopedEvaluationLimits(callLimits)) {
    return EpistemicCallResult{
        .ok            = false,
        .status        = "ScopedRefusal:ResourceLimit",
        .scopedRefusal = ScopedRefusal::ResourceLimit,
    };
  }
  limitsGuard.armed = true;

  // Reset destination to {"outcome": "Empty"} (`S0` constraint #1).
  if (!core_.setLink(h.destRecord, core_.dims().vars, DimVector::POS,
                     h.destResetName)) {
    return EpistemicCallResult{
        .ok            = false,
        .status        = "ScopedRefusal:InvalidOperands",
        .scopedRefusal = ScopedRefusal::InvalidOperands,
    };
  }

  auto &arena = core_.arena();
  const auto tail =
      zigzag::rankTail(arena, core_.home(), core_.dims().pinningCursors);
  zigzag::expectWritten(
      arena.link(tail, core_.dims().pinningCursors, DimVector::POS, h.pinArgs));
  zigzag::expectWritten(
      arena.link(h.pinArgs, core_.dims().cache, DimVector::POS, h.argsRecord));
  if (pinnedRoot) {
    zigzag::expectWritten(arena.link(h.pinArgs, core_.dims().pinningCursors,
                                     DimVector::POS, h.pinRoot));
    zigzag::expectWritten(
        arena.link(h.pinRoot, core_.dims().cache, DimVector::POS, *pinnedRoot));
  }
  ScopePinGuard pinGuard{core_, h.pinArgs, h.pinRoot, pinnedRoot.has_value(),
                         true};

  const CellRef cursor       = vm_.spawnCursor(h.invokeOp, "epistemic_call");
  const ExecutionResult exec = vm_.run(cursor, maxCycles);
  const auto destFields      = readRecordFields(core_, h.destRecord);
  const auto outcomeIt       = destFields.find("outcome");
  const std::string outcome  = outcomeIt != destFields.end()
                                   ? core_.arena().textOf(outcomeIt->second)
                                   : "";

  if (!exec.success || outcome == "Refused") {
    const auto refusal = exec.scopedRefusal;
    if (refusal == ScopedRefusal::TypeMismatch) {
      return EpistemicCallResult{
          .ok            = false,
          .status        = "refuse_InvalidEpistemicState",
          .scopedRefusal = refusal,
      };
    }
    if (refusal == ScopedRefusal::CallbackFault) {
      return EpistemicCallResult{
          .ok            = false,
          .status        = "refuse_EpistemicNumericFault",
          .scopedRefusal = refusal,
      };
    }
    return EpistemicCallResult{
        .ok = false,
        .status =
            "ScopedRefusal:" +
            std::string(refusal ? scopedRefusalName(*refusal) : "Unknown"),
        .scopedRefusal = refusal,
    };
  }
  if (outcome == "Empty") {
    return EpistemicCallResult{.ok = false, .status = "Empty"};
  }

  const auto payloadIt = destFields.find("payload");
  if (payloadIt == destFields.end()) {
    return EpistemicCallResult{.ok = false, .status = "MissingPayload"};
  }
  const auto payloadFields = readRecordFields(core_, payloadIt->second);
  const auto statusIt      = payloadFields.find("status");
  if (statusIt == payloadFields.end()) {
    return EpistemicCallResult{.ok = false, .status = "MissingStatus"};
  }
  const auto statusVal = core_.render(statusIt->second);
  const std::string status =
      statusVal && std::holds_alternative<std::string>(*statusVal)
          ? std::get<std::string>(*statusVal)
          : "";
  if (status != "ok") {
    return EpistemicCallResult{.ok = false, .status = status};
  }

  std::vector<CellValue> outValues;
  outValues.reserve(h.resultFieldOrder.size());
  for (const auto &fieldName : h.resultFieldOrder) {
    if (fieldName == "status") continue;
    const auto fIt = payloadFields.find(fieldName);
    if (fIt == payloadFields.end()) {
      return EpistemicCallResult{.ok = false, .status = "MissingResultField"};
    }
    const auto rendered = core_.render(fIt->second);
    if (!rendered) {
      return EpistemicCallResult{.ok     = false,
                                 .status = "UnreadableResultField"};
    }
    outValues.push_back(*rendered);
  }
  return EpistemicCallResult{
      .ok     = true,
      .status = "ok",
      .values = std::move(outValues),
  };
}

std::vector<CellValue> VortexStdLib::callEpistemic(
    std::string_view path, const std::vector<CellValue> &args,
    const std::size_t maxCycles, const std::optional<CellRef> pinnedRoot) {
  auto res = callEpistemicEx(path, args, maxCycles, pinnedRoot);
  if (!res.ok) {
    return {};
  }
  return std::move(res.values);
}

} // namespace zigzag::vortex
