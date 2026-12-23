// ApplyShape (opcode 102): apply_shape of a shape handle read at run time.
// The plan is read from the handle's cells (vql/shape_apply.cpp); this file
// resolves the targets for each subject, checks the reciprocal claims and
// writes, all inside one savepoint so a refusal leaves every subject as it
// was. It is C++ for the reason ShapeHolds is: it is the body of a query step,
// reads the arena's links and work budget, and shares the mask planner.
#include <format>
#include <map>
#include <tuple>
#include <unordered_map>
#include <variant>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_apply.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_savepoint.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex {

std::expected<VortexVM::ShapeOperands, std::string>
VortexVM::readShapeOperands(const OpcodeKind kind, const CellRef opcode,
                            const std::vector<CellRef> &inputs,
                            const std::vector<CellRef> &slots) {
  const auto refuse = [](std::string message) {
    return std::unexpected{std::move(message)};
  };
  const std::string who{opcodeInfo(kind).identifier};
  // The subjects, the handle's number and the three ceilings.
  if (!acceptsOperands(kind, inputs.size(), slots.size()))
    return refuse(who + " expects subjects, a shape handle, the rule, depth "
                        "and path-step ceilings and one output register");
  if (std::ranges::find(inputs, slots.front()) != inputs.end())
    return refuse(who + " output must not alias an input");
  if (isMemoized(opcode)) return refuse(who + " cannot be memoized");
  if (!core_.preconditionsOf(opcode).empty() ||
      !core_.postconditionsOf(opcode).empty())
    return refuse(who + " does not support pre/postconditions");
  if (std::ranges::any_of(
          inputs,
          [&](const CellRef slot) { return core_.hasPipeline(slot); }) ||
      core_.hasPipeline(slots.front()))
    return refuse(who + " does not support parameter pipelines");
  auto &arena = core_.arena();
  for (const CellRef slot : inputs)
    if (!arena.contains(slot)) return refuse(who + " input slot is missing");
  if (!arena.contains(slots.front()))
    return refuse(who + " output slot is missing");

  const auto integerAt =
      [&](const std::size_t at) -> std::optional<std::int64_t> {
    if (streamSlots_.contains(inputs[at]) ||
        iteratorSlots_.contains(inputs[at]) ||
        cellReferences_.contains(inputs[at]))
      return std::nullopt;
    const auto value = inputValue(inputs[at]);
    if (const auto *held = std::get_if<std::int64_t>(&value)) return *held;
    return std::nullopt;
  };
  const auto count = [&](const std::size_t at) -> std::optional<std::size_t> {
    const auto value = integerAt(at);
    if (!value || *value < 0) return std::nullopt;
    return static_cast<std::size_t>(*value);
  };
  const auto handle   = handleCellOf(kind, inputs);
  const auto maxRules = count(2);
  const auto maxDepth = count(3);
  const auto maxSteps = count(4);
  if (!handle)
    return refuse("VQL a handle operand that is not a shape handle: it names "
                  "no cell of this arena (" +
                  who + " takes the shape's own cell)");
  if (!maxRules || !maxDepth || !maxSteps)
    return refuse(who + "'s ceilings must be non-negative Int64 values");
  return ShapeOperands{.handle   = *handle,
                       .maxRules = *maxRules,
                       .maxDepth = *maxDepth,
                       .maxSteps = *maxSteps};
}

ExecutionResult VortexVM::executeApplyShape(const CellRef opcode,
                                            const std::vector<CellRef> &inputs,
                                            const std::vector<CellRef> &slots) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto operands =
        readShapeOperands(OpcodeKind::ApplyShape, opcode, inputs, slots);
    if (!operands) return fail(operands.error());
    auto &arena          = core_.arena();
    const auto handle    = operands->handle;
    const auto maxRules  = operands->maxRules;
    const auto maxDepth  = operands->maxDepth;
    const auto maxSteps  = operands->maxSteps;
    const auto shapeDims = zigzag::vortex::findShapeDimensions(core_);
    const auto pathDims  = zigzag::vortex::findPathDimensions(core_);
    if (!shapeDims || !pathDims)
      return fail("VQL a shape handle was applied but no shape was ever made "
                  "here");

    std::vector<CellRef> subjects;
    const CellRef in = inputs.front();
    if (iteratorSlots_.contains(in))
      return fail("an iterator register cannot be the subject of ApplyShape");
    if (const auto found = streams_.find(in); found != streams_.end()) {
      if (found->second)
        subjects.insert(subjects.end(), found->second->begin(),
                        found->second->end());
    } else if (streamSlots_.contains(in)) {
      // empty stream
    } else if (const auto cell = resultCell(in)) {
      subjects.push_back(*cell);
    }
    for (const CellRef subject : subjects) {
      if (!arena.contains(subject))
        return fail("ApplyShape subject is not a cell of this arena");
      // What the static lowering refuses for the same subjects.
      if (zigzag::vortex::carriesViewMarker(arena, subject))
        return fail("VQL a dynamic view handle cannot be used by a shape "
                    "projection: a handle carried elsewhere would walk as a "
                    "plain cell with none of the view's rules");
      if (core_.hasPipeline(subject))
        return fail("shape projection target cannot use attached pipelines");
    }

    // One cycle per rule read and per path step, so the run's cycle budget
    // bounds the application as it bounds every other opcode.
    bool spent        = false;
    const auto charge = [&] {
      if (chargeCycle()) return true;
      spent = true;
      return false;
    };
    const auto exhausted = [&] {
      return ExecutionResult::budgetFailure(std::string{maxCyclesMessage},
                                            BudgetDimension::Cycles);
    };
    const zigzag::vortex::ShapeLimits limits{
        .maxRules = maxRules, .maxDepth = maxDepth, .maxPathSteps = maxSteps};
    const auto plan = zigzag::vortex::planShapeApply(
        core_, *shapeDims, *pathDims, handle, limits, charge);
    if (spent) return exhausted();
    if (!plan) return fail(plan.error());

    std::unordered_map<DimRef, std::uint8_t> maskTable;
    maskTable.reserve(plan->mask.size());
    for (const auto &rule : plan->mask)
      maskTable.emplace(rule.dimension, rule.keep);
    if (maskTable.size() > projectionLimits_.maxRules)
      return fail("ApplyShape rule limit exceeded")
          .spentBudget()
          .limitedBy(limit_key::kProjectionMaxRules);

    // Everything the step writes, boxes included, is undone on any refusal.
    zigzag::ArenaSavepoint savepoint(arena);

    // Each assignment's partner for each subject, resolved before anything is
    // masked: a path is read from the subject as it stands.
    const auto &assignments = plan->assignments;
    std::vector<std::vector<CellRef>> targets(
        assignments.size(), std::vector<CellRef>(subjects.size()));
    const zigzag::vortex::ShapeCycleCharge chargeStep{charge};
    // A default writes only where its subject holds no edge on the signed
    // dimension. That is read here, before anything is masked, and only
    // decides the write: the reciprocal check below counts every default as if
    // it applied, so a refusal never depends on which subject has an edge. The
    // mask keeps a surviving default's own edge, so the answer is the same
    // before and after it.
    std::vector<std::vector<bool>> skipped(
        assignments.size(), std::vector<bool>(subjects.size(), false));
    for (std::size_t index = 0; index < assignments.size(); ++index) {
      const auto &assignment = assignments[index];
      if (assignment.mode != zigzag::vortex::ShapeAssignment::Mode::Default)
        continue;
      for (std::size_t at = 0; at < subjects.size(); ++at) {
        arena.consumeWork();
        // linkedMinting, not linked: a neighbour in a loaded store that nobody
        // proxied is still an edge, and linked would call it absent and
        // overwrite it. An Absent-holding neighbour is an edge too.
        skipped[index][at] =
            arena
                .linkedMinting(subjects[at], assignment.dimension,
                               assignment.direction)
                .has_value();
      }
    }
    for (std::size_t index = 0; index < assignments.size(); ++index) {
      const auto &assignment = assignments[index];
      for (std::size_t at = 0; at < subjects.size(); ++at) {
        arena.consumeWork();
        if (assignment.kind == zigzag::vortex::ShapeAssignment::Kind::Scalar) {
          // A fresh copy for each subject, as BoxScalar boxes a literal: a
          // shared one would be taken from the first subject by the second
          // reciprocal link.
          const auto scalar = zigzag::readQueryScalar(
              arena, assignment.source, core_.dims().clone,
              core_.dims().runtimeObjectClaim.value());
          if (!scalar)
            return fail(std::format(
                "ApplyShape cannot read the scalar target of shape rule '{}'",
                assignment.name));
          targets[index][at] = std::visit(
              [&](const auto &value) -> CellRef {
                if constexpr (std::same_as<std::remove_cvref_t<decltype(value)>,
                                           std::string>)
                  return arena.makeCell(value);
                else
                  return arena.makeScalarCell(value);
              },
              *scalar);
          continue;
        }
        const auto walk = zigzag::vortex::walkPath(
            core_, *pathDims, subjects[at], assignment.source,
            {.maxSteps = maxSteps, .chargeStep = chargeStep});
        if (spent) return exhausted();
        if (!walk) return fail(walk.error().message);
        const std::string what = "the path target of shape rule '" +
                                 assignment.name + "' for a subject";
        if (walk->cells.empty())
          return fail(what + " reaches no cell; expected one");
        if (walk->cells.size() > 1)
          return fail("one cardinality violation: " + what +
                      " reaches several cells; expected one");
        targets[index][at] = walk->cells.front();
      }
    }

    // The identity the engine's SameCell compares by: a source cell and its
    // proxies are one, a cell with no source is itself alone.
    std::map<std::tuple<bool, const xanadu::Store *, CellRef>,
             zigzag::vortex::ShapeCellIdentity>
        identities;
    const auto identityOf = [&](const CellRef cell) {
      const auto source = arena.resolveSourceCell(cell);
      const auto key =
          source
              ? std::tuple{true, source->first, source->second}
              : std::tuple{false, static_cast<const xanadu::Store *>(nullptr),
                           cell};
      return identities.emplace(key, identities.size()).first->second;
    };
    if (!assignments.empty()) {
      std::vector<zigzag::vortex::ShapeCellIdentity> subjectIds;
      for (const CellRef subject : subjects)
        subjectIds.push_back(identityOf(subject));
      std::vector<std::vector<zigzag::vortex::ShapeCellIdentity>> targetIds(
          assignments.size());
      for (std::size_t index = 0; index < assignments.size(); ++index)
        for (const CellRef target : targets[index])
          targetIds[index].push_back(identityOf(target));
      if (const auto collision =
              zigzag::vortex::reciprocalCollision(*plan, subjectIds, targetIds))
        return fail(*collision);
    }

    // Masked as MaskLinks masks, by the same planner and writer.
    for (const CellRef subject : subjects) {
      const auto maskPlan = planMaskRemovalsFor(
          "ApplyShape", subject, plan->defaultKeep, maskTable, false);
      if (!maskPlan) return ExecutionResult::refused(maskPlan.error(), opcode);
      if (const auto refusal = removeMaskedLinks("ApplyShape", *maskPlan))
        return ExecutionResult::refused(*refusal, opcode);
    }
    for (std::size_t at = 0; at < subjects.size(); ++at)
      for (std::size_t index = 0; index < assignments.size(); ++index)
        if (!skipped[index][at] &&
            !core_.setLink(subjects[at], assignments[index].dimension,
                           assignments[index].direction, targets[index][at]))
          return fail(std::format(
              "ApplyShape could not link shape rule '{}' for a subject",
              assignments[index].name));
    savepoint.commit();

    const CellRef target = slots.front();
    streamSlots_.insert(target);
    iteratorSlots_.erase(target);
    cellReferences_.erase(target);
    iterators_.erase(target);
    streams_[target] =
        std::make_shared<std::vector<CellRef>>(std::move(subjects));
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

} // namespace zigzag::vortex
