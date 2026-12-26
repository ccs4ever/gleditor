#include "common/xanadu/vortex/module_sandbox.hpp"

#include <algorithm>
#include <utility>

namespace zigzag::vortex::abi {

namespace {

struct IsolatedRow {
  OpcodeKind kind;
  bool allow;
  std::string_view reason;
};

// One entry per row of the opcode table, in ordinal order, mirroring
// tests/samples/vortex/sandbox_isolated.txt (which is the reviewed copy and has
// no reader outside the test). The derivation of the draft: deny a row that
// reads host state, JumpIndirect (a control target read at run time),
// PinHistorical (it reads a host-supplied space fold and sets only `stream`),
// and RunCall and RunResume (their head is an operand that may be chosen at
// run time); allow the rest.
constexpr auto kIsolated = std::to_array<IsolatedRow>({
    {OpcodeKind::Add, true, "core"},
    {OpcodeKind::Sub, true, "core"},
    {OpcodeKind::Mul, true, "core"},
    {OpcodeKind::Div, true, "core"},
    {OpcodeKind::DivMod, true, "core"},
    {OpcodeKind::Mod, true, "core"},
    {OpcodeKind::Neg, true, "core"},
    {OpcodeKind::Eq, true, "core"},
    {OpcodeKind::Neq, true, "core"},
    {OpcodeKind::Lt, true, "core"},
    {OpcodeKind::Lte, true, "core"},
    {OpcodeKind::Gt, true, "core"},
    {OpcodeKind::Gte, true, "core"},
    {OpcodeKind::And, true, "core"},
    {OpcodeKind::Or, true, "core"},
    {OpcodeKind::Not, true, "core"},
    {OpcodeKind::Link, true, "core"},
    {OpcodeKind::Break, true, "core"},
    {OpcodeKind::New, true, "core"},
    {OpcodeKind::Value, true, "core"},
    {OpcodeKind::Splice, true, "core"},
    {OpcodeKind::Clone, true, "core"},
    {OpcodeKind::Jump, true, "core"},
    {OpcodeKind::Branch, true, "core"},
    {OpcodeKind::Call, true, "core"},
    {OpcodeKind::Return, true, "core"},
    {OpcodeKind::Halt, true, "core"},
    {OpcodeKind::Nop, true, "core"},
    {OpcodeKind::Bind, true, "core"},
    {OpcodeKind::Resolve, true, "core"},
    {OpcodeKind::Assert, true, "core"},
    {OpcodeKind::Abs, true, "core"},
    {OpcodeKind::Min, true, "core"},
    {OpcodeKind::Max, true, "core"},
    {OpcodeKind::Clamp, true, "core"},
    {OpcodeKind::Trim, true, "core"},
    {OpcodeKind::ToLower, true, "core"},
    {OpcodeKind::ToUpper, true, "core"},
    {OpcodeKind::Unify, true, "core"},
    {OpcodeKind::IsVar, true, "core"},
    {OpcodeKind::MakeVar, true, "core"},
    {OpcodeKind::MakeTerm, true, "core"},
    {OpcodeKind::Deref, true, "core"},
    {OpcodeKind::Choice, true, "core"},
    {OpcodeKind::Fail, true, "core"},
    {OpcodeKind::Cut, true, "core"},
    {OpcodeKind::ChoiceDepth, true, "core"},
    {OpcodeKind::MatchContract, true, "service"},
    {OpcodeKind::RequireContract, true, "service"},
    {OpcodeKind::CopyCellRefs, true, "core"},
    {OpcodeKind::ClearCellRefs, true, "core"},
    {OpcodeKind::BranchFalseCell, true, "core"},
    {OpcodeKind::StreamClear, true, "core"},
    {OpcodeKind::StreamAppend, true, "core"},
    {OpcodeKind::StreamBegin, true, "core"},
    {OpcodeKind::RankBegin, true, "core"},
    {OpcodeKind::IteratorNext, true, "core"},
    {OpcodeKind::StreamReverseBegin, true, "core"},
    {OpcodeKind::VqlCompare, true, "core"},
    {OpcodeKind::ResumeInit, true, "core"},
    {OpcodeKind::ResumeSet, true, "core"},
    {OpcodeKind::ProbeLink, true, "core"},
    {OpcodeKind::InvokeFrame, true, "core"},
    {OpcodeKind::ReturnFrame, true, "core"},
    {OpcodeKind::ScalarToText, true, "core"},
    {OpcodeKind::VqlAdd, true, "core"},
    {OpcodeKind::BoxScalar, true, "core"},
    {OpcodeKind::ScopedChoice, true, "core"},
    {OpcodeKind::ProbeNamedLink, true, "core"},
    {OpcodeKind::PushGuard, true, "core"},
    {OpcodeKind::PopGuard, true, "core"},
    {OpcodeKind::CheckGuards, true, "core"},
    {OpcodeKind::OpenGuardScope, true, "core"},
    {OpcodeKind::CloseGuardScope, true, "core"},
    {OpcodeKind::BeginMutationGroup, true, "core"},
    {OpcodeKind::EndMutationGroup, true, "core"},
    {OpcodeKind::MaskLinks, true, "core"},
    {OpcodeKind::CreateClosure, true, "core"},
    {OpcodeKind::ApplyClosure, true, "core"},
    {OpcodeKind::RestoreBindings, true, "core"},
    {OpcodeKind::CurrentTimestamp, false, "host-state"},
    {OpcodeKind::Linked, true, "core"},
    {OpcodeKind::Find, true, "core"},
    {OpcodeKind::FieldSet, true, "core"},
    {OpcodeKind::RunCall, false, "runtime-head"},
    {OpcodeKind::RunResume, false, "runtime-head"},
    {OpcodeKind::RelationNext, false, "host-state"},
    {OpcodeKind::DimByName, false, "host-state"},
    {OpcodeKind::Hypertime, false, "host-state"},
    {OpcodeKind::Pow, true, "core"},
    {OpcodeKind::SameCell, true, "core"},
    {OpcodeKind::PinHistorical, false, "host-space"},
    {OpcodeKind::CheckClosureCall, true, "core"},
    {OpcodeKind::GroupBegin, true, "core"},
    {OpcodeKind::GroupNext, true, "core"},
    {OpcodeKind::ProjectTopology, true, "core"},
    {OpcodeKind::MaskProbe, true, "core"},
    {OpcodeKind::CellOfInt, false, "host-state"},
    {OpcodeKind::IntOfCell, false, "host-state"},
    {OpcodeKind::EpochOfCell, false, "host-state"},
    {OpcodeKind::ApplyPath, false, "host-state"},
    {OpcodeKind::ShapeHolds, false, "host-state"},
    {OpcodeKind::ApplyShape, false, "host-state"},
    {OpcodeKind::ShapeProject, false, "host-state"},
    {OpcodeKind::ApplyLens, true, "core"},
    {OpcodeKind::JumpIndirect, false, "control-target"},
    {OpcodeKind::MakeReference, false, "host-state"},
    {OpcodeKind::CellOfReference, false, "host-state"},
    {OpcodeKind::FreshnessOfCell, false, "host-state"},
    {OpcodeKind::IsAbsent, false, "host-state"},
    {OpcodeKind::IsNumber, true, "core"},
    {OpcodeKind::TailInvokeFrame, true, "core"},
    {OpcodeKind::TailApplyClosure, true, "core"},
    {OpcodeKind::StrLen, true, "core"},
    {OpcodeKind::ByteAt, true, "core"},
    {OpcodeKind::StrSlice, true, "core"},
    {OpcodeKind::IntToStr, true, "core"},
    {OpcodeKind::StrToInt, true, "core"},
    {OpcodeKind::ScanPush, false, "host-state"},
    {OpcodeKind::ScanPop, false, "host-state"},
    {OpcodeKind::ScanTab, false, "host-state"},
    {OpcodeKind::ScanMove, false, "host-state"},
    {OpcodeKind::ScanMatch, false, "host-state"},
    {OpcodeKind::ScanMany, false, "host-state"},
    {OpcodeKind::ScanUpto, false, "host-state"},
    {OpcodeKind::ScanAny, false, "host-state"},
    {OpcodeKind::ScanFind, false, "host-state"},
    {OpcodeKind::ScanPos, false, "host-state"},
    {OpcodeKind::ScanSubject, false, "host-state"},
    {OpcodeKind::Point, false, "host-state"},
    {OpcodeKind::Exp, true, "core"},
    {OpcodeKind::Ln, true, "core"},
    {OpcodeKind::Sqrt, true, "core"},
    {OpcodeKind::ScopedEvaluate, false, "host-state"},
    // The callee is a dependency's export, whose own ops instantiate checks
    // against the same profile (the closure walk takes every dependency).
    {OpcodeKind::LinkedCall, true, "core"},
    {OpcodeKind::LinkedCallEach, true, "core"},
    {OpcodeKind::Collect, true, "core"},
    {OpcodeKind::Keep, true, "core"},
    {OpcodeKind::LinkedValue, true, "core"},
    {OpcodeKind::HostRequest, false, "host-state"},
    // A lazy body from another module runs under that module's own checks
    // (the lazy-code check the context installs).
    {OpcodeKind::Delay, true, "core"},
    {OpcodeKind::Force, true, "core"},
    {OpcodeKind::ForceDeep, true, "core"},
    {OpcodeKind::UnifyLazy, true, "core"},
});

constexpr const IsolatedRow *isolatedRow(const OpcodeKind kind) noexcept {
  for (const auto &row : kIsolated)
    if (row.kind == kind) return &row;
  return nullptr;
}

[[nodiscard]] std::string_view dimensionName(const BudgetDimension dimension) {
  switch (dimension) {
  case BudgetDimension::Fuel:
    return "fuel";
  case BudgetDimension::Cycles:
    return "cycles";
  case BudgetDimension::Cells:
    return "cells";
  case BudgetDimension::ScratchBytes:
    return "scratch bytes";
  case BudgetDimension::Depth:
    return "activation depth";
  }
  return "budget";
}

} // namespace

IsolatedDecision isolatedDecision(const OpcodeKind kind) noexcept {
  if (const auto *row = isolatedRow(kind)) return {row->allow, row->reason};
  return {false, "unclassified"};
}

std::string_view profileName(const OpcodeProfile profile) noexcept {
  switch (profile) {
  case OpcodeProfile::Sealed:
    return "Sealed";
  case OpcodeProfile::Isolated:
    return "Isolated";
  case OpcodeProfile::Full:
    return "Full";
  }
  return "unknown";
}

std::optional<RowDenial> rowDenial(const OpcodeInfo &row,
                                   const OpcodeProfile profile,
                                   const std::span<const std::string> services,
                                   const ExtensionRegistry &extensions) {
  if (profile == OpcodeProfile::Sealed) {
    // A sealed artifact is decoded where no module, service or extension
    // exists, so a row that needs one is not sealable even if the mesh
    // evaluator would load it (the two Contract rows).
    if (!row.meshRunnable)
      return RowDenial{.reason = RefusalReason::OpcodeForbidden,
                       .why    = "is not in the sealed mesh allowlist"};
    if (!row.extension.empty())
      return RowDenial{.reason = RefusalReason::OpcodeForbidden,
                       .why = "needs extension " + std::string{row.extension} +
                              ", which a sealed artifact cannot name"};
    if (!row.requiresService.empty())
      return RowDenial{.reason = RefusalReason::OpcodeForbidden,
                       .why    = "reaches service " +
                              std::string{row.requiresService} +
                              ", which a sealed artifact cannot name"};
    return std::nullopt;
  }
  if (profile == OpcodeProfile::Isolated) {
    const auto decision = isolatedDecision(row.kind);
    if (!decision.allow)
      return RowDenial{.reason = RefusalReason::OpcodeForbidden,
                       .why    = "is denied by the Isolated list (" +
                              std::string{decision.reason} + ")"};
  }
  if (!row.extension.empty() && !extensions.has(row.extension))
    return RowDenial{.reason = RefusalReason::OpcodeForbidden,
                     .why    = "needs extension " + std::string{row.extension} +
                            ", which this runtime has not enabled"};
  if (!row.requiresService.empty() &&
      std::ranges::find(services, row.requiresService) == services.end())
    return RowDenial{.reason = RefusalReason::ServiceForbidden,
                     .why    = "reaches service " +
                            std::string{row.requiresService} +
                            ", which the profile does not list"};
  return std::nullopt;
}

Result<std::vector<std::string>>
checkOpcodeProfile(const std::span<const OpRow> ops, const std::string &path,
                   const SandboxProfile &profile,
                   const ExtensionRegistry &extensions,
                   const RowLookup &lookup) {
  std::vector<std::string> reached;
  for (std::size_t position = 0; position < ops.size(); ++position) {
    const OpRow &op       = ops[position];
    const OpcodeInfo *row = op.ordinal ? lookup(*op.ordinal) : nullptr;
    // Built only on refusal: a module holds thousands of ops.
    const auto where = [&] {
      return path + " op " + std::to_string(position) + " (cell " +
             std::to_string(op.op) + ")";
    };
    if (row == nullptr)
      return std::unexpected(
          refused(RefusalReason::OpcodeForbidden,
                  where() +
                      " holds no opcode ordinal of the runtime's table, which "
                      "the " +
                      std::string{profileName(profile.opcodes)} +
                      " profile cannot admit"));
    if (const auto denial =
            rowDenial(*row, profile.opcodes, profile.services, extensions))
      return std::unexpected(
          refused(denial->reason,
                  where() + " is the opcode " + std::string{row->identifier} +
                      " (ordinal " + std::to_string(*op.ordinal) + "), which " +
                      denial->why + " (profile " +
                      std::string{profileName(profile.opcodes)} + ")"));
    // A HostRequest's service is named by the op, not by its row.
    if (row->kind == OpcodeKind::HostRequest && op.service.empty())
      return std::unexpected(refused(
          RefusalReason::ServiceForbidden,
          where() +
              " asks its host for a service that its code does not name"));
    if (!op.service.empty() &&
        std::ranges::find(profile.services, op.service) ==
            profile.services.end())
      return std::unexpected(refused(RefusalReason::ServiceForbidden,
                                     where() + " asks for the host's service " +
                                         op.service +
                                         ", which the profile does not list"));
    if (!op.service.empty() || !row->requiresService.empty()) {
      const std::string service{op.service.empty() ? row->requiresService
                                                   : op.service};
      if (std::ranges::find(reached, service) == reached.end())
        reached.push_back(service);
    }
  }
  std::ranges::sort(reached);
  return reached;
}

std::span<const std::string>
effectiveServices(const SandboxState &state) noexcept {
  return state.profile.services;
}

std::optional<Fault> checkServices(const SandboxState &state) {
  const auto allowed = effectiveServices(state);
  for (const auto &service : state.used)
    if (std::ranges::find(allowed, service) == allowed.end())
      return refused(RefusalReason::ServiceForbidden,
                     "the instance's code reaches service " + service +
                         ", which the instance may no longer use");
  return std::nullopt;
}

std::optional<Fault> spentQuota(const SandboxState &state) {
  const auto &left = state.remainder;
  const auto spent = [&](const BudgetDimension dimension) {
    return Fault{.kind    = FaultKind::Budget,
                 .detail  = BudgetDetail{dimension},
                 .message = "instance quota: the " +
                            std::string{dimensionName(dimension)} +
                            " allowance of the instance is spent"};
  };
  if (left.fuel && *left.fuel == 0) return spent(BudgetDimension::Fuel);
  if (left.cycles && *left.cycles == 0) return spent(BudgetDimension::Cycles);
  if (left.cells && *left.cells == 0) return spent(BudgetDimension::Cells);
  if (left.scratchBytes && *left.scratchBytes == 0)
    return spent(BudgetDimension::ScratchBytes);
  return std::nullopt;
}

BudgetLimit narrower(const BudgetLimit &a, const BudgetLimit &b) {
  const auto least = [](const auto &x, const auto &y) {
    if (!x) return y;
    if (!y) return x;
    return std::min(x, y);
  };
  return {.fuel            = least(a.fuel, b.fuel),
          .cycles          = least(a.cycles, b.cycles),
          .cells           = least(a.cells, b.cells),
          .scratchBytes    = least(a.scratchBytes, b.scratchBytes),
          .activationDepth = least(a.activationDepth, b.activationDepth)};
}

void spendQuota(BudgetLimit &remainder, const Usage &usage) noexcept {
  const auto take = [](auto &left, const std::uint64_t used) {
    if (left) *left -= std::min<std::uint64_t>(*left, used);
  };
  take(remainder.fuel, usage.fuel);
  take(remainder.cycles, usage.cycles);
  take(remainder.cells, usage.cells);
  take(remainder.scratchBytes, usage.scratchBytes);
}

QuotaBound quotaBound(const BudgetLimit &remainder,
                      const BudgetLimit &allowed) {
  QuotaBound bound;
  const auto binds = [&](const BudgetDimension dimension, const auto &left,
                         const auto &allowance) {
    if (left && (!allowance || *left <= *allowance))
      bound.set(static_cast<std::size_t>(dimension));
  };
  binds(BudgetDimension::Fuel, remainder.fuel, allowed.fuel);
  binds(BudgetDimension::Cycles, remainder.cycles, allowed.cycles);
  binds(BudgetDimension::Cells, remainder.cells, allowed.cells);
  binds(BudgetDimension::ScratchBytes, remainder.scratchBytes,
        allowed.scratchBytes);
  return bound;
}

void noteQuota(Fault &fault, const QuotaBound &bound) {
  if (fault.kind != FaultKind::Budget) return;
  const auto dimension = budgetDimensionOf(fault);
  if (!dimension || !bound.test(static_cast<std::size_t>(*dimension))) return;
  fault.message = "instance quota: " + fault.message;
}

} // namespace zigzag::vortex::abi
