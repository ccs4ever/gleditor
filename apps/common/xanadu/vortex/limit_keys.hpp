/**
 * @file limit_keys.hpp
 * @brief The `system://settings` key of every Vortex VM, logic and stdlib
 *        limit row, written once (design/projects/limits-as-settings.md §2).
 *
 * Standard library only. The row tables beside each limits struct take their
 * key from here, and so does the site that refuses at that limit: a stop
 * carries its row's key as data (`ExecutionResult::limitKey`), so no consumer
 * names a row by reading a message. Renaming a key is one edit here.
 */
#ifndef COMMON_XANADU_VORTEX_LIMIT_KEYS_HPP
#define COMMON_XANADU_VORTEX_LIMIT_KEYS_HPP

#include <string_view>

namespace zigzag::vortex::limit_key {

// -- FrameLimits -----------------------------------------------------------
inline constexpr std::string_view kFrameMaxDepth = "vortex.frame.max_depth";
inline constexpr std::string_view kFrameMaxLocals =
    "vortex.frame.max_locals_per_frame";
inline constexpr std::string_view kFrameMaxDescriptorRecords =
    "vortex.frame.max_descriptor_records";
inline constexpr std::string_view kFrameMaxBackingCells =
    "vortex.frame.max_backing_cells";
inline constexpr std::string_view kFrameMaxRetainedGroups =
    "vortex.frame.max_retained_groups_references";

// -- LogicalClosureLimits --------------------------------------------------
inline constexpr std::string_view kClosureMaxDescriptorRecords =
    "vortex.closure.max_descriptor_records";
inline constexpr std::string_view kClosureMaxCaptureStreams =
    "vortex.closure.max_capture_streams";
inline constexpr std::string_view kClosureMaxAppliedStreams =
    "vortex.closure.max_applied_streams";
inline constexpr std::string_view kClosureMaxCapturedRefs =
    "vortex.closure.max_captured_refs";
inline constexpr std::string_view kClosureMaxValueRecords =
    "vortex.closure.max_value_records";
inline constexpr std::string_view kClosureMaxEnvironmentRecords =
    "vortex.closure.max_environment_records";
inline constexpr std::string_view kClosureMaxValuesCreated =
    "vortex.closure.max_values_created";
inline constexpr std::string_view kClosureMaxEnvironmentCells =
    "vortex.closure.max_environment_cells_created";
inline constexpr std::string_view kClosureMaxInvocationRefs =
    "vortex.closure.max_invocation_refs";
inline constexpr std::string_view kClosureMaxMetadataBytes =
    "vortex.closure.max_metadata_bytes";
inline constexpr std::string_view kClosureMaxMetadataRelations =
    "vortex.closure.max_metadata_relations";

// -- GuardLimits -----------------------------------------------------------
inline constexpr std::string_view kGuardMaxGuards = "vortex.guard.max_guards";
inline constexpr std::string_view kGuardMaxCapturedCells =
    "vortex.guard.max_captured_cells";
inline constexpr std::string_view kGuardMaxDiagnosticBytes =
    "vortex.guard.max_diagnostic_bytes";
inline constexpr std::string_view kGuardMaxScopes = "vortex.guard.max_scopes";
inline constexpr std::string_view kGuardMaxGroupDepth =
    "vortex.guard.max_mutation_group_depth";
inline constexpr std::string_view kGuardMaxGroupParticipants =
    "vortex.guard.max_group_participants";
inline constexpr std::string_view kGuardMaxGroupCycles =
    "vortex.guard.max_mutation_group_cycles";

// -- ScopedChoiceLimits ----------------------------------------------------
inline constexpr std::string_view kChoiceMaxDepth = "vortex.choice.max_depth";
inline constexpr std::string_view kChoiceMaxSnapshotEntries =
    "vortex.choice.max_snapshot_entries";

// -- LogicalBindingsLimits -------------------------------------------------
inline constexpr std::string_view kBindingsMaxSlots =
    "vortex.bindings.max_slots";
inline constexpr std::string_view kBindingsMaxReferences =
    "vortex.bindings.max_references";
inline constexpr std::string_view kBindingsMaxDescriptorRecords =
    "vortex.bindings.max_descriptor_records";
inline constexpr std::string_view kBindingsMaxMetadataBytes =
    "vortex.bindings.max_metadata_bytes";
inline constexpr std::string_view kBindingsMaxMetadataRelations =
    "vortex.bindings.max_metadata_relations";
inline constexpr std::string_view kBindingsMaxInspectionWork =
    "vortex.bindings.max_inspection_work";
inline constexpr std::string_view kBindingsMaxRestores =
    "vortex.bindings.max_restores";
inline constexpr std::string_view kBindingsMaxRestoredSlots =
    "vortex.bindings.max_restored_slots";
inline constexpr std::string_view kBindingsMaxRestoredReferences =
    "vortex.bindings.max_restored_references";

// -- ProjectionLimits ------------------------------------------------------
inline constexpr std::string_view kProjectionMaxRules =
    "vortex.projection.max_rules";
inline constexpr std::string_view kProjectionMaxLinksPerOwner =
    "vortex.projection.max_links_per_owner";
inline constexpr std::string_view kProjectionMaxSnapshotCandidates =
    "vortex.projection.max_snapshot_candidates";
inline constexpr std::string_view kProjectionMaxSnapshotWork =
    "vortex.projection.max_snapshot_work";

// -- StepLimits: one VM step's own bounds, and the run default -------------
inline constexpr std::string_view kStepMaxParameterPipeline =
    "vortex.step.max_parameter_pipeline";
inline constexpr std::string_view kStepMaxNameBytes =
    "vortex.step.max_name_bytes";
inline constexpr std::string_view kRunMaxCycles = "vortex.run.max_cycles";

// -- LogicLimits -----------------------------------------------------------
inline constexpr std::string_view kLogicMaxCycles = "vortex.logic.max_cycles";
inline constexpr std::string_view kLogicMaxFrameDepth =
    "vortex.logic.max_frame_depth";
inline constexpr std::string_view kLogicMaxLocals =
    "vortex.logic.max_locals_per_frame";
inline constexpr std::string_view kLogicMaxSolutions =
    "vprolog.solve.max_solutions";
inline constexpr std::string_view kLogicMaxProviderArity =
    "vortex.logic.max_provider_arity";
inline constexpr std::string_view kLogicMaxRelationArity =
    "vortex.logic.max_relation_arity";

// -- OrParallelLimits ------------------------------------------------------
inline constexpr std::string_view kOrParallelMaxCycles =
    "vortex.or_parallel.max_cycles";
inline constexpr std::string_view kOrParallelMaxPathSteps =
    "vortex.or_parallel.max_path_steps";

// -- StdLibLimits ----------------------------------------------------------
inline constexpr std::string_view kIoMaxInputBytes =
    "vortex.io.max_input_bytes";
inline constexpr std::string_view kPromoteMaxCells = "vortex.promote.max_cells";

// -- EpistemicLimits: the scope a scored call is granted ------------------
inline constexpr std::string_view kEpistemicMinTraversalWork =
    "vortex.epistemic.min_traversal_work";
inline constexpr std::string_view kEpistemicWorkPerCycle =
    "vortex.epistemic.work_per_cycle";
inline constexpr std::string_view kEpistemicMinBytes =
    "vortex.epistemic.min_bytes";
inline constexpr std::string_view kEpistemicMaxDepth =
    "vortex.epistemic.max_scope_depth";
inline constexpr std::string_view kEpistemicMaxFields =
    "vortex.epistemic.max_fields";
inline constexpr std::string_view kEpistemicMaxScopes =
    "vortex.epistemic.max_nested_scopes";

} // namespace zigzag::vortex::limit_key

#endif // COMMON_XANADU_VORTEX_LIMIT_KEYS_HPP
