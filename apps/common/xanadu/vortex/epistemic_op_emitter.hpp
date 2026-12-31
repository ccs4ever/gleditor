/**
 * @file epistemic_op_emitter.hpp
 * @brief Shared pure-opcode ScopedEvaluate graph builder for P19 epistemic
 * numerics (`std:epistemic` and `epistemic-scope-1` query callbacks).
 *
 * Device-free engine header (I4-D2 §6.2). Emits closed `effect_graph` subgraphs
 * whose constants, navigation strings, and status codes all enter via `args`,
 * with every wing slot and binding register wrapped as a marked `OpHandle`.
 */
#ifndef COMMON_XANADU_VORTEX_EPISTEMIC_OP_EMITTER_HPP
#define COMMON_XANADU_VORTEX_EPISTEMIC_OP_EMITTER_HPP

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

/// Entry and normal fallthrough exit of a single-entry, single-fallthrough
/// pure-opcode subgraph emitted inside `ScopedEvaluate`.
struct EpistemicSubgraph {
  std::optional<CellRef> entry;
  std::optional<CellRef> exit;
};

/// Pure-opcode ScopedEvaluate descriptor & graph builder shared between
/// `std:epistemic/*` routines and actor query lowering (`epistemic-scope-1`).
class EpistemicOpEmitter {
public:
  EpistemicOpEmitter(VortexCore &core, VortexVM &vm)
      : core_(core), vm_(vm), relocDim_(core.arena().ensureDimension(
                                  xanadu::cellRelocationDimension)) {}

  /// Intern @p text once per emitter and create a cell referencing that span.
  CellRef internCell(std::string_view text) {
    auto &arena = core_.arena();
    const std::string key(text);
    auto it = spanCache_.find(key);
    if (it == spanCache_.end()) {
      it = spanCache_.emplace(key, arena.intern(text)).first;
    }
    const CellRef cell = arena.makeCell();
    const auto span    = it->second;
    zigzag::expectWritten(arena.setContent(
        cell, std::span<const xanadu::PrimediaSpan>{&span, 1}));
    return cell;
  }

  /// Allocate a marked `OpHandle` cell pointing at @p target (if present).
  CellRef mintHandle(std::optional<CellRef> target = std::nullopt) {
    auto &arena     = core_.arena();
    const CellRef h = arena.makeCell();
    if (target) {
      zigzag::expectWritten(
          arena.setValueBits(h, xanadu::ValueKind::OpHandle, *target));
    }
    zigzag::expectWritten(arena.link(h, relocDim_, DimVector::POS,
                                     internCell(xanadu::cellRelocationMarker)));
    return h;
  }

  CellRef scopeList(std::span<const CellRef> items) {
    auto &arena        = core_.arena();
    const CellRef root = internCell("[]");
    CellRef tail       = root;
    bool first         = true;
    for (const CellRef item : items) {
      zigzag::expectWritten(
          arena.link(tail, first ? core_.dims().grab : core_.dims().step,
                     DimVector::POS, item));
      tail  = item;
      first = false;
    }
    return root;
  }

  CellRef scopeList(std::initializer_list<CellRef> items) {
    return scopeList(std::span<const CellRef>{items.begin(), items.size()});
  }

  CellRef
  scopeRecord(std::string_view tag,
              std::span<const std::pair<std::string_view, CellRef>> fields) {
    auto &arena          = core_.arena();
    const CellRef root   = internCell(tag);
    const CellRef marker = internCell("");
    zigzag::expectWritten(
        arena.link(root, core_.dims().vars, DimVector::POS, marker));
    CellRef tail = marker;
    for (const auto &[name, value] : fields) {
      const CellRef fieldCell = internCell(name);
      zigzag::expectWritten(
          arena.link(tail, core_.dims().vars, DimVector::POS, fieldCell));
      zigzag::expectWritten(
          arena.link(fieldCell, core_.dims().values, DimVector::POS, value));
      tail = fieldCell;
    }
    return root;
  }

  CellRef scopeRecord(
      std::string_view tag,
      std::initializer_list<std::pair<std::string_view, CellRef>> fields) {
    return scopeRecord(tag,
                       std::span<const std::pair<std::string_view, CellRef>>{
                           fields.begin(), fields.size()});
  }

  CellRef scopeField(std::string_view name, std::string_view kind,
                     std::optional<std::string_view> pinnedRoot = std::nullopt,
                     std::optional<std::int64_t> maxBytes = std::nullopt) {
    std::vector<std::pair<std::string_view, CellRef>> fields{
        {"name", internCell(name)},
        {"kind", internCell(kind)},
    };
    if (pinnedRoot) {
      fields.emplace_back("pinned_root", internCell(*pinnedRoot));
    }
    if (maxBytes) {
      fields.emplace_back("max_bytes", core_.arena().makeScalarCell(*maxBytes));
    }
    return scopeRecord("ScopeFieldSchema", fields);
  }

  CellRef scopeBinding(CellRef reg, std::string_view target,
                       std::string_view kind) {
    return scopeRecord("ScopeBinding", {{"register", mintHandle(reg)},
                                        {"target", internCell(target)},
                                        {"kind", internCell(kind)}});
  }

  /// Mint an opcode with OpHandle-wrapped wings and append it to `graphOps_`.
  CellRef op(OpcodeKind kind, std::span<const CellRef> ins,
             std::span<const CellRef> outs) {
    const CellRef node = vm_.mintOpcode(kind);
    auto attachWing    = [&](DimVector side, std::span<const CellRef> regs) {
      CellRef tail = node;
      bool first   = true;
      for (const CellRef reg : regs) {
        const CellRef slot = mintHandle(reg);
        zigzag::expectWritten(core_.arena().link(
            tail, first ? core_.dims().grab : core_.dims().step,
            first ? side : DimVector::POS, slot));
        tail  = slot;
        first = false;
      }
    };
    if (!ins.empty()) attachWing(DimVector::POS, ins);
    if (!outs.empty()) attachWing(DimVector::NEG, outs);
    graphOps_.push_back(node);
    return node;
  }

  CellRef op(OpcodeKind kind, std::initializer_list<CellRef> ins = {},
             std::initializer_list<CellRef> outs = {}) {
    return op(kind, std::span<const CellRef>{ins.begin(), ins.size()},
              std::span<const CellRef>{outs.begin(), outs.size()});
  }

  /// Mint a Nop node (for completion or internal join target) in `graphOps_`.
  CellRef mintNop() {
    const CellRef node = vm_.mintOpcode(OpcodeKind::Nop);
    graphOps_.push_back(node);
    return node;
  }

  void spin(CellRef from, CellRef to) {
    zigzag::expectWritten(
        core_.arena().link(from, core_.dims().spin, DimVector::POS, to));
  }

  /// 1-input `Add` copies Float/Int/Bool/Str bit-for-bit without whitespace
  /// trimming (`vortex_vm.cpp:2680`).
  CellRef copy(CellRef src, CellRef dst) {
    return op(OpcodeKind::Add, {src}, {dst});
  }

  CellRef jump(CellRef targetOp) {
    return op(OpcodeKind::Jump, {targetOp}, {});
  }

  /// Jumps to @p trueTargetOp when @p condReg is truthy; falls through on
  /// false.
  CellRef branch(CellRef condReg, CellRef trueTargetOp) {
    return op(OpcodeKind::Branch, {condReg, trueTargetOp}, {});
  }

  struct ArgFieldSpec {
    std::string name;
    std::string kind;
    CellValue initialValue;
    std::optional<std::string> pinnedRoot;
    std::optional<std::int64_t> maxBytes;
    bool isUserArg{true};
  };

  struct ResultFieldSpec {
    std::string name;
    std::string kind;
    std::optional<std::string> pinnedRoot;
    std::optional<std::int64_t> maxBytes;
  };

  struct BindingSpec {
    CellRef reg;
    std::string target;
    std::string kind;
  };

  /// Register a user-supplied argument field (`arg.<name>`).
  CellRef addArg(std::string_view name, std::string_view kind,
                 CellValue initialValue,
                 std::optional<std::string_view> pinnedRoot = std::nullopt,
                 std::optional<std::int64_t> maxBytes       = std::nullopt) {
    const CellRef reg = allocReg("arg." + std::string(name), kind);
    argSpecs_.push_back(ArgFieldSpec{
        .name         = std::string(name),
        .kind         = std::string(kind),
        .initialValue = std::move(initialValue),
        .pinnedRoot =
            pinnedRoot ? std::optional<std::string>(*pinnedRoot) : std::nullopt,
        .maxBytes  = maxBytes,
        .isUserArg = true,
    });
    return reg;
  }

  /// Register a result leaf (`result.<name>`).
  CellRef addResult(std::string_view name, std::string_view kind,
                    std::optional<std::string_view> pinnedRoot = std::nullopt,
                    std::optional<std::int64_t> maxBytes       = std::nullopt) {
    const CellRef reg = allocReg("result." + std::string(name), kind);
    resultSpecs_.push_back(ResultFieldSpec{
        .name = std::string(name),
        .kind = std::string(kind),
        .pinnedRoot =
            pinnedRoot ? std::optional<std::string>(*pinnedRoot) : std::nullopt,
        .maxBytes = maxBytes,
    });
    return reg;
  }

  /// Register a shared Float constant in `args` once and return its register.
  CellRef constFloat(std::string_view key, double value) {
    const std::string k(key);
    if (const auto it = constRegs_.find(k); it != constRegs_.end()) {
      return it->second;
    }
    const CellRef reg = allocReg("arg." + k, "Float");
    argSpecs_.push_back(ArgFieldSpec{
        .name         = k,
        .kind         = "Float",
        .initialValue = value,
        .isUserArg    = false,
    });
    constRegs_.emplace(k, reg);
    return reg;
  }

  /// Register a shared Bool constant in `args` once and return its register.
  CellRef constBool(std::string_view key, bool value) {
    const std::string k(key);
    if (const auto it = constRegs_.find(k); it != constRegs_.end()) {
      return it->second;
    }
    const CellRef reg = allocReg("arg." + k, "Bool");
    argSpecs_.push_back(ArgFieldSpec{
        .name         = k,
        .kind         = "Bool",
        .initialValue = value,
        .isUserArg    = false,
    });
    constRegs_.emplace(k, reg);
    return reg;
  }

  /// Register a shared Str constant in `args` once and return its register.
  CellRef constStr(std::string_view key, std::string_view value,
                   std::int64_t minMaxBytes = 64) {
    const std::string k(key);
    if (const auto it = constRegs_.find(k); it != constRegs_.end()) {
      return it->second;
    }
    const auto maxBytes = std::max<std::int64_t>(
        minMaxBytes, static_cast<std::int64_t>(value.size()));
    const CellRef reg = allocReg("arg." + k, "Str");
    argSpecs_.push_back(ArgFieldSpec{
        .name         = k,
        .kind         = "Str",
        .initialValue = std::string(value),
        .maxBytes     = maxBytes,
        .isUserArg    = false,
    });
    constRegs_.emplace(k, reg);
    return reg;
  }

  /// Register a fresh `temp.t<N>` register of @p kind.
  CellRef allocTemp(std::string_view kind = "Float") {
    return allocReg("temp.t" + std::to_string(nextTemp_++), kind);
  }

  CellRef outcomeReg() {
    if (!outcomeReg_) {
      outcomeReg_ = allocReg("outcome", "Str");
    }
    return *outcomeReg_;
  }

  CellRef errorReg() {
    if (!errorReg_) {
      errorReg_ = allocReg("error", "Str");
    }
    return *errorReg_;
  }

  struct BuiltDescriptor {
    CellRef descriptor;
    CellRef argsRecord;
    std::vector<CellRef> userArgCells;
    std::vector<std::string> userArgKinds;
    std::vector<std::string> resultFieldOrder;
  };

  /// Materialize `args_schema`, `result_schema`, `bindings`,
  /// `epistemic-scope-1` descriptor, and initial `Arguments` record.
  [[nodiscard]] BuiltDescriptor buildDescriptor() {
    std::vector<CellRef> argFieldCells;
    std::vector<std::pair<std::string_view, CellRef>> argRecordFields;
    std::vector<CellRef> userArgCells;
    std::vector<std::string> userArgKinds;
    argFieldCells.reserve(argSpecs_.size());
    argRecordFields.reserve(argSpecs_.size());

    for (const auto &spec : argSpecs_) {
      argFieldCells.push_back(
          scopeField(spec.name, spec.kind, spec.pinnedRoot, spec.maxBytes));
      CellRef valCell;
      if (spec.kind == "Float") {
        valCell =
            core_.arena().makeScalarCell(std::get<double>(spec.initialValue));
      } else if (spec.kind == "Int") {
        valCell = core_.arena().makeScalarCell(
            std::get<std::int64_t>(spec.initialValue));
      } else if (spec.kind == "Bool") {
        valCell =
            core_.arena().makeScalarCell(std::get<bool>(spec.initialValue));
      } else if (spec.kind == "Str") {
        const auto &s = std::get<std::string>(spec.initialValue);
        valCell = spec.isUserArg ? core_.arena().makeCell(s) : internCell(s);
      } else if (spec.kind == "PinnedRef") {
        valCell = mintHandle();
      } else {
        valCell = internCell("()");
      }
      argRecordFields.emplace_back(spec.name, valCell);
      if (spec.isUserArg) {
        userArgCells.push_back(valCell);
        userArgKinds.push_back(spec.kind);
      }
    }

    std::vector<CellRef> resultFieldCells;
    std::vector<std::string> resultOrder;
    resultFieldCells.reserve(resultSpecs_.size());
    resultOrder.reserve(resultSpecs_.size());
    for (const auto &spec : resultSpecs_) {
      resultFieldCells.push_back(
          scopeField(spec.name, spec.kind, spec.pinnedRoot, spec.maxBytes));
      resultOrder.push_back(spec.name);
    }

    const CellRef argsSchema = scopeRecord(
        "ScopeRecordSchema", {{"fields", scopeList(argFieldCells)}});
    const CellRef resultSchema = scopeRecord(
        "ScopeRecordSchema", {{"fields", scopeList(resultFieldCells)}});

    std::vector<CellRef> graphHandles;
    graphHandles.reserve(graphOps_.size());
    for (const CellRef node : graphOps_) {
      graphHandles.push_back(mintHandle(node));
    }

    std::vector<CellRef> bindingCells;
    bindingCells.reserve(bindings_.size());
    for (const auto &b : bindings_) {
      bindingCells.push_back(scopeBinding(b.reg, b.target, b.kind));
    }

    const CellRef desc    = scopeRecord("epistemic-scope-1",
                                        {{"args_schema", argsSchema},
                                         {"result_schema", resultSchema},
                                         {"effect_graph", scopeList(graphHandles)},
                                         {"bindings", scopeList(bindingCells)}});
    const CellRef argsRec = scopeRecord("Arguments", argRecordFields);
    return BuiltDescriptor{
        .descriptor       = desc,
        .argsRecord       = argsRec,
        .userArgCells     = std::move(userArgCells),
        .userArgKinds     = std::move(userArgKinds),
        .resultFieldOrder = std::move(resultOrder),
    };
  }

  [[nodiscard]] VortexCore &core() noexcept { return core_; }
  [[nodiscard]] VortexVM &vm() noexcept { return vm_; }

private:
  CellRef allocReg(std::string target, std::string_view kind) {
    const CellRef priv = core_.arena().makeCell();
    const CellRef reg  = mintHandle(priv);
    bindings_.push_back(BindingSpec{
        .reg    = reg,
        .target = std::move(target),
        .kind   = std::string(kind),
    });
    return reg;
  }

  VortexCore &core_;
  VortexVM &vm_;
  DimRef relocDim_;
  std::unordered_map<std::string, xanadu::PrimediaSpan> spanCache_;
  std::vector<CellRef> graphOps_;
  std::vector<ArgFieldSpec> argSpecs_;
  std::vector<ResultFieldSpec> resultSpecs_;
  std::vector<BindingSpec> bindings_;
  std::unordered_map<std::string, CellRef> constRegs_;
  std::size_t nextTemp_{0};
  std::optional<CellRef> outcomeReg_;
  std::optional<CellRef> errorReg_;
};

/// Linear opcode sequence builder over `EpistemicOpEmitter`.
class EpistemicSeq {
public:
  explicit EpistemicSeq(EpistemicOpEmitter &e) : e_(e) {}

  CellRef add(CellRef opNode) {
    append({opNode, opNode});
    return opNode;
  }

  void append(EpistemicSubgraph sub) {
    if (!sub.entry || !sub.exit) return;
    if (empty_)
      entry_ = *sub.entry;
    else
      e_.spin(tail_, *sub.entry);
    tail_  = *sub.exit;
    empty_ = false;
  }

  CellRef jumpTo(CellRef targetOp) { return add(e_.jump(targetOp)); }

  [[nodiscard]] EpistemicSubgraph subgraph() const noexcept {
    if (empty_) return {};
    return {entry_, tail_};
  }

  /// The first op added; the sequence must not be empty.
  [[nodiscard]] CellRef entry() const { return subgraph().entry.value(); }
  /// The last op added; the sequence must not be empty.
  [[nodiscard]] CellRef tail() const { return subgraph().exit.value(); }

private:
  EpistemicOpEmitter &e_;
  // Plain cells beside one flag: GCC takes an optional's unset value for one
  // that is read (-Wmaybe-uninitialized).
  bool empty_{true};
  CellRef entry_{};
  CellRef tail_{};
};

// -- I4-2 Pure-Opcode Epistemic Scoring Emitters ------------------------------
// Implemented in apps/common/xanadu/vortex/vortex_stdlib_epistemic_score.cpp.

/// Emit `if (!condReg) goto targetOp;` onto @p seq.
void emitJumpIfFalse(EpistemicOpEmitter &e, EpistemicSeq &seq, CellRef condReg,
                     CellRef targetOp);

/// Emit `if (!(lhs <cmp> rhs)) goto refuseOp;` onto @p seq.
void emitRequireCmp(EpistemicOpEmitter &e, EpistemicSeq &seq, OpcodeKind cmp,
                    CellRef lhs, CellRef rhs, CellRef refuseOp);

/// Sets @p outBoolReg = true iff @p valReg is finite (`-DBL_MAX <= x <=
/// DBL_MAX`), never producing a non-finite Double output.
EpistemicSubgraph emitFiniteCheck(EpistemicOpEmitter &e, CellRef valReg,
                                  CellRef outBoolReg);

/// Branches to @p refuseOp unless @p valReg is finite.
EpistemicSubgraph emitRequireFinite(EpistemicOpEmitter &e, CellRef valReg,
                                    CellRef refuseOp);

/// 18-term Horner series for expm1(y) on |y| <= 0.5 (T0, zero libm calls).
EpistemicSubgraph emitExpm1Series(EpistemicOpEmitter &e, CellRef yReg,
                                  CellRef outReg);

/// `betaPair(alpha, beta)` -> `(p, q)` (T0, I4-D1 §3.2). Refuses on
/// non-finite, non-positive, or overflowing `alpha + beta`.
EpistemicSubgraph emitBetaPair(EpistemicOpEmitter &e, CellRef alphaReg,
                               CellRef betaReg, CellRef outPReg,
                               CellRef outQReg, CellRef refuseInvalidOp);

/// `betaVar(alpha, beta)` -> `v = (p * q) / ((alpha + beta) + 1.0)` (T0,
/// I4-D1 §3.2).
EpistemicSubgraph emitBetaVar(EpistemicOpEmitter &e, CellRef alphaReg,
                              CellRef betaReg, CellRef outVReg,
                              CellRef refuseInvalidOp);

/// `shrink(alpha, beta, c)` -> `(w, 1-w)` (T0, O9 / I4-D1 §6).
EpistemicSubgraph emitShrink(EpistemicOpEmitter &e, CellRef alphaReg,
                             CellRef betaReg, CellRef cReg, CellRef outPReg,
                             CellRef outQReg, CellRef refuseInvalidOp);

/// `decay(p0, q0, age, tau)` -> `(w, 1-w)` (T0 when `x < 0.5` or `hl > 1100`,
/// T1 otherwise; I4-D1 §3.3).
EpistemicSubgraph emitDecay(EpistemicOpEmitter &e, CellRef p0Reg, CellRef q0Reg,
                            CellRef ageReg, CellRef tauReg, CellRef outPReg,
                            CellRef outQReg, CellRef refuseInvalidOp);

/// `clampLogit(p, q, eps)` -> `ln(clamp(p)/clamp(q))` (T1, I4-D1 §3.4).
EpistemicSubgraph emitClampLogit(EpistemicOpEmitter &e, CellRef pReg,
                                 CellRef qReg, CellRef epsReg,
                                 CellRef outEllReg, CellRef refuseInvalidOp);

/// `sigmoid(s)` -> `(W, 1-W)` (T1, I4-D1 §3.4).
EpistemicSubgraph emitSigmoid(EpistemicOpEmitter &e, CellRef sReg,
                              CellRef outWReg, CellRef outWcReg,
                              CellRef refuseInvalidOp);

// -- I4-3 Pure-Opcode Epistemic Pooling & Decision Emitters -----------------
// Implemented in apps/common/xanadu/vortex/vortex_stdlib_epistemic_pool.cpp.

/// Guarded addition `outReg = lhsReg + rhsReg`, branching to @p refuseNumericOp
/// if the IEEE binary64 sum would overflow.
EpistemicSubgraph emitGuardedAdd(EpistemicOpEmitter &e, CellRef lhsReg,
                                 CellRef rhsReg, CellRef outReg,
                                 CellRef refuseNumericOp);

/// Guarded Neumaier compensated-sum step `(sReg, cReg) += termReg`
/// (`I4-D1` §3.5), branching to @p refuseNumericOp on overflow.
EpistemicSubgraph emitNeumaierStep(EpistemicOpEmitter &e, CellRef sReg,
                                   CellRef cReg, CellRef termReg,
                                   CellRef refuseNumericOp);

/// `sumC(list)` -> `outSumReg` (T0, I4-D1 §3.5). Walks `listPinReg` (`first`/
/// `next`) of Float cells in supplied order.
EpistemicSubgraph emitSumC(EpistemicOpEmitter &e, CellRef listPinReg,
                           CellRef outSumReg, CellRef refuseNumericOp);

/// `nEff(g, rho)` -> `g / (1 + (g - 1) * rho)` (T0, I4-D1 §3.1).
EpistemicSubgraph emitNEff(EpistemicOpEmitter &e, CellRef gReg, CellRef rhoReg,
                           CellRef outNEffReg, CellRef refuseInvalidOp);

/// `pool(groups, eps)` -> `(s, W, 1-W)` and optionally `(A, n_eff)` when
/// @p computeGuard is true (`I4-D1` §3.5, §5.3).
EpistemicSubgraph emitPool(EpistemicOpEmitter &e, CellRef groupsPinReg,
                           CellRef epsReg, bool computeGuard, CellRef outSReg,
                           CellRef outWReg, CellRef outWcReg, CellRef outAReg,
                           CellRef outNeffReg, CellRef refuseInvalidOp,
                           CellRef refuseNumericOp);

/// `at_least(W, one_minus_W, theta)` -> Bool (`I4-D1` §3.6).
EpistemicSubgraph emitAtLeast(EpistemicOpEmitter &e, CellRef wReg,
                              CellRef wcReg, CellRef thetaReg, CellRef outOkReg,
                              CellRef refuseInvalidOp);

/// `pool_guard(W, one_minus_W, theta, A, n_eff, has_decay)` ->
/// `(b_s, guard, distance, marginal)` (`I4-D1` §5.3).
EpistemicSubgraph emitPoolGuard(EpistemicOpEmitter &e, CellRef wReg,
                                CellRef wcReg, CellRef thetaReg, CellRef aReg,
                                CellRef nEffReg, CellRef hasDecayReg,
                                CellRef outBsReg, CellRef outGuardReg,
                                CellRef outDistReg, CellRef outMarginalReg,
                                CellRef refuseInvalidOp);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_EPISTEMIC_OP_EMITTER_HPP
