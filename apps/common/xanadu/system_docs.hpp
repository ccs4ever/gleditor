/**
 * @file system_docs.hpp
 * @brief Sovereign system xanadocs managing runtime parameters.
 */
#ifndef XUDU_SYSTEM_DOCS_H
#define XUDU_SYSTEM_DOCS_H

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include "common/xanadu/bridge_config.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/tension_layout.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"
#include <gleditor/radial_menu.hpp>
#include <gleditor/ui/theme.hpp>

#include <gleditor/cpp26.hpp>

namespace zigzag {
class Manifold;
} // namespace zigzag

namespace xanadu {

class SpanReader;

/**
 * @brief The kinds of sovereign system xanadocs managing runtime parameters.
 */
enum class SystemDocKind : std::uint8_t {
  Keymap,
  Settings,
  Layout,
  UI,
  Pouches,
  Count
};

[[nodiscard]] constexpr std::string_view
systemDocName(const SystemDocKind kind) noexcept {
  switch (kind) {
  case SystemDocKind::Keymap:
    return "keymap";
  case SystemDocKind::Settings:
    return "settings";
  case SystemDocKind::Layout:
    return "layout";
  case SystemDocKind::UI:
    return "ui";
  case SystemDocKind::Pouches:
    return "pouches";
  case SystemDocKind::Count:
    return "unknown";
  }
  return "unknown";
}

[[nodiscard]] constexpr std::string_view
systemDocUri(const SystemDocKind kind) noexcept {
  switch (kind) {
  case SystemDocKind::Keymap:
    return "system://keymap";
  case SystemDocKind::Settings:
    return "system://settings";
  case SystemDocKind::Layout:
    return "system://layout";
  case SystemDocKind::UI:
    return "system://ui";
  case SystemDocKind::Pouches:
    return "system://pouches";
  case SystemDocKind::Count:
    return "system://unknown";
  }
  return "system://unknown";
}

[[nodiscard]] inline std::optional<SystemDocKind>
systemDocKindFromUri(const std::string_view uri) noexcept {
  if (uri == "system://keymap") {
    return SystemDocKind::Keymap;
  }
  if (uri == "system://settings") {
    return SystemDocKind::Settings;
  }
  if (uri == "system://layout") {
    return SystemDocKind::Layout;
  }
  if (uri == "system://ui") {
    return SystemDocKind::UI;
  }
  if (uri == "system://pouches") {
    return SystemDocKind::Pouches;
  }
  return std::nullopt;
}

[[nodiscard]] std::string defaultSystemDocSchema(SystemDocKind kind);
[[nodiscard]] std::string defaultSystemDocNotes(SystemDocKind kind);
[[nodiscard]] std::filesystem::path systemDocDirectory(SystemDocKind kind);

class Store;

// Standardized dimensional constants for system store cell geometry:
inline constexpr std::string_view kDimDims           = "d.dims";
inline constexpr std::string_view kDimVars           = "d.vars";
inline constexpr std::string_view kDimValues         = "d.values";
inline constexpr std::string_view kDimGroups         = "d.groups";
inline constexpr std::string_view kDimSubgroups      = "d.subgroups";
inline constexpr std::string_view kDimClone          = "d.clone";
inline constexpr std::string_view kDimNotes          = "d.notes";
inline constexpr std::string_view kDimAlias          = "d.alias";
inline constexpr std::string_view kDimVocab          = "d.vocab";
inline constexpr std::string_view kDimOverlayTargets = "d.overlay-targets";
inline constexpr std::string_view kDimOverlayClaims  = "d.overlay-claims";
inline constexpr std::string_view kDimSchemas        = "d.schemas";
inline constexpr std::string_view kDimAlternates     = "d.alternates";
inline constexpr std::string_view kDimDefault        = "d.default";
/// An integer schema type clone's inclusive lower and upper bound, each a cell
/// posward from the clone like its default. They belong to the system, not the
/// user: ensureSetting writes them from the setting's spec on every start.
inline constexpr std::string_view kDimMin = "d.min";
inline constexpr std::string_view kDimMax = "d.max";
/// A setting's ordered cell arguments, hung posward from its master cell:
/// each cell is one argument. A keymap binding keeps a routine's call
/// arguments here, and input.modalGlobalCommands keeps one allowed command
/// per cell, so neither is words in the setting's value. Its presence is also
/// what marks a keymap store as the shape this build reads (see
/// requireKeymapShape).
inline constexpr std::string_view kDimArgs = "d.args";

/// The top-level group of system://keymap whose members are user macros. A
/// macro is a member of this group; its name is never a prefix.
inline constexpr std::string_view kKeymapMacroGroup = "macro";

namespace palette {
// WCAG AAA OkLCH Palette constants
inline constexpr std::uint32_t kIdentityGold   = 0xE5C07BFFU;
inline constexpr std::uint32_t kCelestialCyan  = 0x38BDF8FFU;
inline constexpr std::uint32_t kAmethystPurple = 0xC084FCFFU;
inline constexpr std::uint32_t kEmeraldMint    = 0x34D399FFU;
inline constexpr std::uint32_t kCoralCrimson   = 0xFB7185FFU;
} // namespace palette

namespace settings {
// WCAG AAA OkLCH Palette Tokens
inline constexpr std::string_view kPaletteIdentityGold = "palette.identityGold";
inline constexpr std::string_view kPaletteCelestialCyan =
    "palette.celestialCyan";
inline constexpr std::string_view kPaletteAmethystPurple =
    "palette.amethystPurple";
inline constexpr std::string_view kPaletteEmeraldMint  = "palette.emeraldMint";
inline constexpr std::string_view kPaletteCoralCrimson = "palette.coralCrimson";

inline constexpr std::string_view kUiScale           = "ui.scale";
inline constexpr std::string_view kUiFontScale       = "ui.fontScale";
inline constexpr std::string_view kUiSafeMarginShare = "ui.safeMarginShare";
inline constexpr std::string_view kUiMinFontPx       = "ui.minFontPx";
inline constexpr std::string_view kUiMinTouchPx      = "ui.minTouchPx";
[[nodiscard]] std::string uiFontFamilyKey(gleditor::ui::FontRole);
[[nodiscard]] std::string uiFontPointsKey(gleditor::ui::FontRole);

// Layout
inline constexpr std::string_view kColumns      = "columns";
inline constexpr std::string_view kPageWidthPx  = "pageWidthPx";
inline constexpr std::string_view kPageHeightPx = "pageHeightPx";
/// On-screen height, in screen pixels, of a line of document text at the
/// camera's default zoom and wherever it frames a passage for reading.
inline constexpr std::string_view kReadableTextPx     = "readableTextPx";
inline constexpr std::string_view kTransclusionPrisms = "transclusionPrisms";
inline constexpr std::string_view kTransclusionLoom   = "transclusionLoom";
inline constexpr std::string_view kXanalinkRibbons    = "xanalinkRibbons";
inline constexpr std::string_view kPouchDock          = "pouchDock";
inline constexpr std::string_view kPouchWidthPx       = "pouchWidthPx";
inline constexpr std::string_view kPhysicsKRepel      = "physics.kRepel";
inline constexpr std::string_view kPhysicsKPlane      = "physics.kPlane";
inline constexpr std::string_view kPhysicsKAlign      = "physics.kAlign";
inline constexpr std::string_view kPhysicsKTier       = "physics.kTier";
inline constexpr std::string_view kPhysicsKDamping    = "physics.kDamping";
inline constexpr std::string_view kPhysicsBackgroundDepthZ =
    "physics.backgroundDepthZ";
inline constexpr std::string_view kPhysicsDefaultGap = "physics.defaultGap";
inline constexpr std::string_view kPhysicsSettleVelocityThreshold =
    "physics.settleVelocityThreshold";
inline constexpr std::string_view kPhysicsMaxForce    = "physics.maxForce";
inline constexpr std::string_view kPhysicsMaxVelocity = "physics.maxVelocity";
inline constexpr std::string_view kPhysicsTimeStep    = "physics.timeStep";
inline constexpr std::string_view kBeamsBandStrandLimit =
    "beams.bandStrandLimit";
inline constexpr std::string_view kBeamsBandStrandPitch =
    "beams.bandStrandPitch";
inline constexpr std::string_view kBeamsBandFillAlpha = "beams.bandFillAlpha";
inline constexpr std::string_view kBeamsStubWidthOfBeam =
    "beams.stubWidthOfBeam";
inline constexpr std::string_view kBeamsStubMinOfLine = "beams.stubMinOfLine";
inline constexpr std::string_view kBeamsMarginKerf    = "beams.marginKerf";
inline constexpr std::string_view kBeamsBypassDepthPerDoc =
    "beams.bypassDepthPerDoc";
inline constexpr std::string_view kBeamsBypassDepthLimit =
    "beams.bypassDepthLimit";
inline constexpr std::string_view kBeamsCurveSegments = "beams.curveSegments";
inline constexpr std::string_view kBeamsLoomBundlingEnabled =
    "beams.loomBundlingEnabled";
inline constexpr std::string_view kBeamsLoomAlpha      = "beams.loomAlpha";
inline constexpr std::string_view kBeamsLoomHoverAlpha = "beams.loomHoverAlpha";
inline constexpr std::string_view kBeamsZFightJitterAmplitude =
    "beams.zFightJitterAmplitude";
inline constexpr std::string_view kBeamsActiveZBoost = "beams.activeZBoost";
inline constexpr std::string_view kZigzagCellHorizontalPaddingPx =
    "zigzag.cellHorizontalPaddingPx";
inline constexpr std::string_view kZigzagCellVerticalPaddingPx =
    "zigzag.cellVerticalPaddingPx";
inline constexpr std::string_view kZigzagCellBandGapPx = "zigzag.cellBandGapPx";
inline constexpr std::string_view kZigzagContentMaxWidthPx =
    "zigzag.contentMaxWidthPx";
inline constexpr std::string_view kZigzagTopologyMaxWidthPx =
    "zigzag.topologyMaxWidthPx";
inline constexpr std::string_view kZigzagRankClearancePx =
    "zigzag.rankClearancePx";
inline constexpr std::string_view kZigzagHudHorizontalPaddingPx =
    "zigzag.hudHorizontalPaddingPx";
inline constexpr std::string_view kZigzagHudVerticalPaddingPx =
    "zigzag.hudVerticalPaddingPx";
inline constexpr std::string_view kZigzagHudColumnGapPx =
    "zigzag.hudColumnGapPx";
inline constexpr std::string_view kZigzagMinReadableTextPx =
    "zigzag.minReadableTextPx";
inline constexpr std::string_view kZigzagConnectionBeamWidthPx =
    "zigzag.connectionBeamWidthPx";

// Bridge Runtime Configuration
inline constexpr std::string_view kBridgeCellRadius = "bridge.cellRadius";
inline constexpr std::string_view kBridgeBackgroundDepthZ =
    "bridge.backgroundDepthZ";
inline constexpr std::string_view kBridgeBackgroundOpacity =
    "bridge.backgroundOpacity";
inline constexpr std::string_view kBridgeSatelloidAlignment =
    "bridge.satelloid.alignment";
inline constexpr std::string_view kBridgeSatelloidTether =
    "bridge.satelloid.tether";
inline constexpr std::string_view kBridgeSatelloidMass =
    "bridge.satelloid.mass";
inline constexpr std::string_view kBridgeSatelloidGap = "bridge.satelloid.gap";
inline constexpr std::string_view kBridgeSatelloidWidth =
    "bridge.satelloid.width";
inline constexpr std::string_view kBridgeSatelloidHeight =
    "bridge.satelloid.height";
inline constexpr std::string_view kBridgeTetherControlDepth =
    "bridge.tether.controlDepth";
inline constexpr std::string_view kBridgeTetherSegments =
    "bridge.tether.segments";
inline constexpr std::string_view kBridgeTetherDepthThreshold =
    "bridge.tether.depthThreshold";
inline constexpr std::string_view kBridgeTetherColour = "bridge.tether.colour";
inline constexpr std::string_view kBridgeLoomBundling = "bridge.loom.bundling";
inline constexpr std::string_view kBridgeLoomAlpha    = "bridge.loom.alpha";
inline constexpr std::string_view kBridgeLoomHoverAlpha =
    "bridge.loom.hoverAlpha";

// Settings
inline constexpr std::string_view kFontSize        = "fontSize";
inline constexpr std::string_view kFontFamily      = "fontFamily";
inline constexpr std::string_view kLineHeight      = "lineHeight";
inline constexpr std::string_view kTheme           = "theme";
inline constexpr std::string_view kAutoSaveSeconds = "autoSaveSeconds";
inline constexpr std::string_view kPublicationPollSeconds =
    "publicationPollSeconds";
inline constexpr std::string_view kThemeBackground = "theme.background";
inline constexpr std::string_view kPagePaperColour = "page.paperColour";
inline constexpr std::string_view kPageInkColour   = "page.inkColour";
inline constexpr std::string_view kVortexWorkerThreads =
    "vortex.worker_threads";
inline constexpr std::string_view kVortexParallelThreshold =
    "vortex.parallel_threshold";
inline constexpr std::string_view kVortexOrParallelSearch =
    "vortex.or_parallel_search";
inline constexpr std::string_view kVortexStdlibSource = "vortex.stdlib_source";

// Module ABI limits (design/vortex-module-abi.md §7.8). Their defaults are
// zigzag::vortex::RuntimeLimits (vortex/runtime_limits.hpp).
inline constexpr std::string_view kVortexModuleMaxClosureCells =
    "vortex.module.max_closure_cells";
inline constexpr std::string_view kVortexModuleMaxCompilerClosureCells =
    "vortex.module.max_compiler_closure_cells";
inline constexpr std::string_view kVortexModuleMaxManifestBytes =
    "vortex.module.max_manifest_bytes";
inline constexpr std::string_view kVortexModuleMaxDescriptorRecords =
    "vortex.module.max_descriptor_records";
inline constexpr std::string_view kVortexModuleMaxDependencies =
    "vortex.module.max_dependencies";
inline constexpr std::string_view kVortexAbiMaxHandles =
    "vortex.abi.max_handles";
inline constexpr std::string_view kVortexAbiMaxScopeDepth =
    "vortex.abi.max_scope_depth";
inline constexpr std::string_view kVortexAbiReclaimCells =
    "vortex.abi.reclaim_cells";
inline constexpr std::string_view kVortexCallMaxFuel  = "vortex.call.max_fuel";
inline constexpr std::string_view kVortexCallMaxCells = "vortex.call.max_cells";
inline constexpr std::string_view kVortexCallMaxScratchBytes =
    "vortex.call.max_scratch_bytes";
inline constexpr std::string_view kVortexCallMaxDepth = "vortex.call.max_depth";
inline constexpr std::string_view kVortexCallMaxCycles =
    "vortex.call.max_cycles";
inline constexpr std::string_view kVortexGoalMaxIterations =
    "vortex.goal.max_iterations";
inline constexpr std::string_view kVortexMeshMaxArtifactNodes =
    "vortex.mesh.max_artifact_nodes";

// VQL shape ceilings (vql/shape_limits.hpp holds the defaults)
inline constexpr std::string_view kVqlShapeMaxRules = "vql.shape.max_rules";
inline constexpr std::string_view kVqlShapeMaxDepth = "vql.shape.max_depth";
inline constexpr std::string_view kVqlPathMaxSteps  = "vql.path.max_steps";
inline constexpr std::string_view kVqlReclaimTriggerCells =
    "vql.reclaim.trigger_cells";
inline constexpr std::string_view kVqlHeldClosureMaxNodes =
    "vql.held_closure.max_nodes";

// Vagent actor-executor policy (design/vagent-actor-executor.md §4.1/§4.2)
inline constexpr std::string_view kVagentReadyPerMessage =
    "vagent.ready_per_message";
inline constexpr std::string_view kVagentJournalSize = "vagent.journal_size";
inline constexpr std::string_view kVagentConditionTurnFuel =
    "vagent.condition_turn_fuel";
inline constexpr std::string_view kVagentMaxIntentions =
    "vagent.max_intentions";
inline constexpr std::string_view kVagentMaxTimers  = "vagent.max_timers";
inline constexpr std::string_view kVagentMaxPending = "vagent.max_pending";
inline constexpr std::string_view kVagentMaxHostDeliveries =
    "vagent.max_host_deliveries";
inline constexpr std::string_view kVagentMaxClausesPerPredicate =
    "vagent.max_clauses_per_predicate";
inline constexpr std::string_view kVagentMaxClausesPerGoal =
    "vagent.max_clauses_per_goal";
inline constexpr std::string_view kVagentReclaimDeadline =
    "vagent.reclaim_deadline";
inline constexpr std::string_view kVagentMaxLiveCells = "vagent.max_live_cells";
inline constexpr std::string_view kVagentCompactEvery = "vagent.compact_every";
inline constexpr std::string_view kVagentMaxActors    = "vagent.max_actors";
inline constexpr std::string_view kVagentMaxMailbox   = "vagent.max_mailbox";
inline constexpr std::string_view kVagentMaxDeliveries =
    "vagent.max_deliveries";
inline constexpr std::string_view kVagentValueOperations =
    "vagent.value_operations";
inline constexpr std::string_view kVagentBeliefEventDepth =
    "vagent.belief_event_depth";
inline constexpr std::string_view kVagentConditionFuel =
    "vagent.condition_fuel";
inline constexpr std::string_view kVagentMaintainBackoff =
    "vagent.maintain_backoff";
inline constexpr std::string_view kVagentMaintainBackoffMs =
    "vagent.maintain_backoff_ms";
inline constexpr std::string_view kVagentSendRetries = "vagent.send_retries";
inline constexpr std::string_view kVagentSendRetryInterval =
    "vagent.send_retry_interval";
inline constexpr std::string_view kVagentSendRetryIntervalMs =
    "vagent.send_retry_interval_ms";
inline constexpr std::string_view kVagentRenewFraction =
    "vagent.renew_fraction";
inline constexpr std::string_view kVagentMaxInstructions =
    "vagent.max_instructions";
inline constexpr std::string_view kVagentSpawnStamp = "vagent.spawn_stamp";
inline constexpr std::string_view kVagentMaxSources = "vagent.max_sources";
inline constexpr std::string_view kVagentMaxCandidates =
    "vagent.max_candidates";
inline constexpr std::string_view kVagentScopeDepth =
    "vagent.epistemic_scope_depth";
inline constexpr std::string_view kVagentNestedScopes =
    "vagent.epistemic_nested_scopes";
inline constexpr std::string_view kVagentEpistemicHistory =
    "vagent.epistemic_history";
inline constexpr std::string_view kVagentEpistemicDedup =
    "vagent.epistemic_dedup";
inline constexpr std::string_view kVagentEpistemicKeysPerSource =
    "vagent.epistemic_keys_per_source";
inline constexpr std::string_view kVagentEpistemicIngressQueue =
    "vagent.epistemic_ingress_queue";
inline constexpr std::string_view kVagentEpistemicIngressQueuePerSource =
    "vagent.epistemic_ingress_queue_per_source";
inline constexpr std::string_view kVagentEpistemicOutcomeLog =
    "vagent.epistemic_outcome_log";
inline constexpr std::string_view kVagentEpistemicCells =
    "vagent.epistemic_cells";
inline constexpr std::string_view kVagentEpistemicIngestPerWake =
    "vagent.epistemic_ingest_per_wake";
inline constexpr std::string_view kVagentEpistemicArenaSlots =
    "vagent.epistemic_arena_slots";
inline constexpr std::string_view kVagentAdmissionPauseMs =
    "vagent.admission_pause_ms";
inline constexpr std::string_view kVagentEpistemicHealthHalfLife =
    "vagent.epistemic_health_half_life";
inline constexpr std::string_view kVagentEpistemicSuspectFraction =
    "vagent.epistemic_suspect_fraction";
inline constexpr std::string_view kVagentEpistemicSuspectMinEvents =
    "vagent.epistemic_suspect_min_events";
inline constexpr std::string_view kVagentEpistemicHealthReplayRing =
    "vagent.epistemic_health_replay_ring";
inline constexpr std::string_view kVagentEpistemicHealthSequenceGap =
    "vagent.epistemic_health_sequence_gap";
inline constexpr std::string_view kVagentEpistemicHealthPending =
    "vagent.epistemic_health_pending";
inline constexpr std::string_view kVagentEpistemicHealthPendingPerGrant =
    "vagent.epistemic_health_pending_per_grant";
inline constexpr std::string_view kVagentEpistemicControlPerWake =
    "vagent.epistemic_control_per_wake";
inline constexpr std::string_view kVagentEpistemicHealthReasons =
    "vagent.epistemic_health_reasons";
inline constexpr std::string_view kVagentEpistemicHealthDeviceReasons =
    "vagent.epistemic_health_device_reasons";
inline constexpr std::string_view kVagentEpistemicHealthEvidenceReasons =
    "vagent.epistemic_health_evidence_reasons";
inline constexpr std::string_view kVagentEpistemicHealthActions =
    "vagent.epistemic_health_actions";
inline constexpr std::string_view kVagentEpistemicReportIntervalMs =
    "vagent.epistemic_report_interval_ms";
inline constexpr std::string_view kVagentEpistemicSignedMessageBytes =
    "vagent.epistemic_signed_message_bytes";
inline constexpr std::string_view kVagentEpistemicDelegationCache =
    "vagent.epistemic_delegation_cache";
inline constexpr std::string_view kVagentEpistemicVerifyPerPeer =
    "vagent.epistemic_verify_per_peer";
inline constexpr std::string_view kVagentEpistemicWallRollbackMs =
    "vagent.epistemic_wall_rollback_ms";
inline constexpr std::string_view kVagentEpistemicIncarnationStep =
    "vagent.epistemic_incarnation_step";
inline constexpr std::string_view kVagentEpistemicClockDriftPpm =
    "vagent.epistemic_clock_drift_ppm";
inline constexpr std::string_view kVagentEpistemicClockRepairFraction =
    "vagent.epistemic_clock_repair_fraction";
inline constexpr std::string_view kVagentEpistemicClockPairIntervalMs =
    "vagent.epistemic_clock_pair_interval_ms";
inline constexpr std::string_view kVagentEpistemicClockPairTimeoutMs =
    "vagent.epistemic_clock_pair_timeout_ms";
inline constexpr std::string_view kVagentEpistemicWallSyncUncertaintyMs =
    "vagent.epistemic_wall_sync_uncertainty_ms";
inline constexpr std::string_view kVagentEpistemicMaxPathLatenessMs =
    "vagent.epistemic_max_path_lateness_ms";
inline constexpr std::string_view kVagentEpistemicTimeClassHalfLife =
    "vagent.epistemic_time_class_half_life";
inline constexpr std::string_view kVagentEpistemicTimeSuspectFraction =
    "vagent.epistemic_time_suspect_fraction";
inline constexpr std::string_view kVagentEpistemicCommonCauseSources =
    "vagent.epistemic_common_cause_sources";
inline constexpr std::string_view kVagentEpistemicCommonCauseWindowMs =
    "vagent.epistemic_common_cause_window_ms";
inline constexpr std::string_view kVagentEpistemicClockLineage =
    "vagent.epistemic_clock_lineage";
inline constexpr std::string_view kVagentEpistemicSteadyDriftPpm =
    "vagent.epistemic_steady_drift_ppm";
inline constexpr std::string_view kVagentEpistemicHeartbeatFloorMs =
    "vagent.epistemic_heartbeat_floor_ms";
inline constexpr std::string_view kVagentEpistemicFreezeMinReadings =
    "vagent.epistemic_freeze_min_readings";
inline constexpr std::string_view kVagentEpistemicFreezeMajority =
    "vagent.epistemic_freeze_majority";
inline constexpr std::string_view kVagentEpistemicSequenceGapNote =
    "vagent.epistemic_sequence_gap_note";
inline constexpr std::string_view kVagentEpistemicGateHalfLife =
    "vagent.epistemic_gate_half_life";
inline constexpr std::string_view kVagentEpistemicGateSuspectFraction =
    "vagent.epistemic_gate_suspect_fraction";
inline constexpr std::string_view kVagentEpistemicGateSuspectMinEvents =
    "vagent.epistemic_gate_suspect_min_events";
inline constexpr std::string_view kVagentEpistemicGateFaultFraction =
    "vagent.epistemic_gate_fault_fraction";
inline constexpr std::string_view kVagentEpistemicGateFaultMinEvents =
    "vagent.epistemic_gate_fault_min_events";
inline constexpr std::string_view kVagentEpistemicGateSlowHalfLife =
    "vagent.epistemic_gate_slow_half_life";
inline constexpr std::string_view kVagentEpistemicGateSlowFraction =
    "vagent.epistemic_gate_slow_fraction";
inline constexpr std::string_view kVagentEpistemicGateSlowMinEvents =
    "vagent.epistemic_gate_slow_min_events";
inline constexpr std::string_view kVagentEpistemicLedgerCap =
    "vagent.epistemic_ledger_cap";
inline constexpr std::string_view kVagentEpistemicLedgerGlobalCap =
    "vagent.epistemic_ledger_global_cap";
inline constexpr std::string_view kVagentEpistemicTokenCap =
    "vagent.epistemic_token_cap";
inline constexpr std::string_view kVagentEpistemicTokenRetentionTurns =
    "vagent.epistemic_token_retention_turns";
inline constexpr std::string_view kVagentEpistemicVerifyPendingLifeTurns =
    "vagent.epistemic_verify_pending_life_turns";
inline constexpr std::string_view kVagentEpistemicVerifyRetransmitBoundTurns =
    "vagent.epistemic_verify_retransmit_bound_turns";
inline constexpr std::string_view kVagentTuiBorders = "vagent.tui.borders";
inline constexpr std::string_view kVagentTuiHistorySize =
    "vagent.tui.history_size";
inline constexpr std::string_view kVagentTuiSplitThreshold =
    "vagent.tui.split_threshold";
inline constexpr std::string_view kVagentTuiMaxLogEntries =
    "vagent.tui.max_log_entries";
inline constexpr std::string_view kVagentTuiQuerySolutionLimit =
    "vagent.tui.query_solution_limit";
inline constexpr std::string_view kVagentTuiInspectDepth =
    "vagent.tui.inspect_depth";

// UI
inline constexpr std::string_view kTabBarVisible       = "tabBarVisible";
inline constexpr std::string_view kStatusBarVisible    = "statusBarVisible";
inline constexpr std::string_view kHypertimeMapVisible = "hypertimeMapVisible";
inline constexpr std::string_view kNotificationPosition =
    "notificationPosition";
inline constexpr std::string_view kNotificationDurationMs =
    "notificationDurationMs";
inline constexpr std::string_view kRadialMenuRadius = "radialMenu.radius";
inline constexpr std::string_view kRadialMenuInnerRadius =
    "radialMenu.innerRadius";
// The overview panel. Colours are RGBA8, most significant byte red.
inline constexpr std::string_view kOverviewVisible  = "overview.visible";
inline constexpr std::string_view kOverviewWidthPx  = "overview.widthPx";
inline constexpr std::string_view kOverviewHeightPx = "overview.heightPx";
inline constexpr std::string_view kOverviewLeftPx   = "overview.leftPx";
inline constexpr std::string_view kOverviewBottomPx = "overview.bottomPx";
inline constexpr std::string_view kOverviewBackgroundColour =
    "overview.backgroundColour";
inline constexpr std::string_view kOverviewPageColour = "overview.pageColour";
inline constexpr std::string_view kOverviewViewportColour =
    "overview.viewportColour";
inline constexpr std::string_view kOverviewMarkColour = "overview.markColour";
inline constexpr std::string_view kSatelloidCardWidthPx =
    "satelloidCard.widthPx";
inline constexpr std::string_view kSatelloidCardHeightPx =
    "satelloidCard.heightPx";
inline constexpr std::string_view kSatelloidCardMaxWidthShare =
    "satelloidCard.maxWidthShare";
inline constexpr std::string_view kSatelloidCardMaxHeightShare =
    "satelloidCard.maxHeightShare";
inline constexpr std::string_view kSatelloidCardMaxLines =
    "satelloidCard.maxLines";
inline constexpr std::string_view kTetherRootWidth = "tether.rootWidthPx";
inline constexpr std::string_view kTetherTipWidth  = "tether.tipWidthPx";
inline constexpr std::string_view kTetherSag       = "tether.sagPx";
inline constexpr std::string_view kTetherSagShare  = "tether.sagShare";
inline constexpr std::string_view kTetherPointerRadius =
    "tether.pointerRadiusPx";
inline constexpr std::string_view kTetherPointerGap = "tether.pointerGapPx";
inline constexpr std::string_view kTetherTexturePeriod =
    "tether.texturePeriodPx";
inline constexpr std::string_view kTetherTextureStrength =
    "tether.textureStrength";
inline constexpr std::string_view kTetherColour        = "tether.colour";
inline constexpr std::string_view kTetherReducedMotion = "tether.reducedMotion";
inline constexpr std::string_view kTetherCardWidthPx   = "tetherCard.widthPx";
inline constexpr std::string_view kTetherCardHeightPx  = "tetherCard.heightPx";
inline constexpr std::string_view kTetherCardMaxWidthShare =
    "tetherCard.maxWidthShare";
inline constexpr std::string_view kTetherCardMaxHeightShare =
    "tetherCard.maxHeightShare";
inline constexpr std::string_view kTetherCardMaxLines = "tetherCard.maxLines";
inline constexpr std::string_view kHullCardWidthPx    = "hullCard.widthPx";
inline constexpr std::string_view kHullCardHeightPx   = "hullCard.heightPx";
inline constexpr std::string_view kHullCardMaxWidthShare =
    "hullCard.maxWidthShare";
inline constexpr std::string_view kHullCardMaxHeightShare =
    "hullCard.maxHeightShare";
inline constexpr std::string_view kHullCardMaxLines = "hullCard.maxLines";
inline constexpr std::string_view kQuotationModalWidthPx =
    "quotationModal.widthPx";
inline constexpr std::string_view kQuotationModalHeightPx =
    "quotationModal.heightPx";
inline constexpr std::string_view kQuotationModalMaxWidthShare =
    "quotationModal.maxWidthShare";
inline constexpr std::string_view kQuotationModalMaxHeightShare =
    "quotationModal.maxHeightShare";
inline constexpr std::string_view kEvidenceModalWidthPx =
    "evidenceModal.widthPx";
inline constexpr std::string_view kEvidenceModalHeightPx =
    "evidenceModal.heightPx";
inline constexpr std::string_view kEvidenceModalMaxWidthShare =
    "evidenceModal.maxWidthShare";
inline constexpr std::string_view kEvidenceModalMaxHeightShare =
    "evidenceModal.maxHeightShare";
inline constexpr std::string_view kTelescopeModalWidthPx =
    "telescopeModal.widthPx";
inline constexpr std::string_view kTelescopeModalHeightPx =
    "telescopeModal.heightPx";
inline constexpr std::string_view kTelescopeModalMaxWidthShare =
    "telescopeModal.maxWidthShare";
inline constexpr std::string_view kTelescopeModalMaxHeightShare =
    "telescopeModal.maxHeightShare";
inline constexpr std::string_view kHypertimeModalWidthPx =
    "hypertimeModal.widthPx";
inline constexpr std::string_view kHypertimeModalHeightPx =
    "hypertimeModal.heightPx";
inline constexpr std::string_view kHypertimeModalMaxWidthShare =
    "hypertimeModal.maxWidthShare";
inline constexpr std::string_view kHypertimeModalMaxHeightShare =
    "hypertimeModal.maxHeightShare";
inline constexpr std::string_view kPouchPanelWidthPx = "pouchPanel.widthPx";
inline constexpr std::string_view kPouchPanelMaxWidthShare =
    "pouchPanel.maxWidthShare";
inline constexpr std::string_view kPouchPanelMaxHeightShare =
    "pouchPanel.maxHeightShare";
inline constexpr std::string_view kStorePanelWidthPx = "storePanel.widthPx";
inline constexpr std::string_view kStorePanelMaxWidthShare =
    "storePanel.maxWidthShare";
inline constexpr std::string_view kStorePanelMaxHeightShare =
    "storePanel.maxHeightShare";
// The selected-link panel. Colours are RGBA8, most significant byte red.
inline constexpr std::string_view kLinkPanelFont     = "linkPanel.font";
inline constexpr std::string_view kLinkPanelMaxLines = "linkPanel.maxLines";
inline constexpr std::string_view kLinkPanelMaxWidthShare =
    "linkPanel.maxWidthShare";
inline constexpr std::string_view kLinkPanelMaxHeightShare =
    "linkPanel.maxHeightShare";
inline constexpr std::string_view kLinkPanelMarginPx  = "linkPanel.marginPx";
inline constexpr std::string_view kLinkPanelTopPx     = "linkPanel.topPx";
inline constexpr std::string_view kLinkPanelPaddingPx = "linkPanel.paddingPx";
inline constexpr std::string_view kLinkPanelLineGapPx = "linkPanel.lineGapPx";
inline constexpr std::string_view kLinkPanelBackgroundColour =
    "linkPanel.backgroundColour";
inline constexpr std::string_view kLinkPanelTextColour = "linkPanel.textColour";
inline constexpr std::string_view kLinkPanelMutedColour =
    "linkPanel.mutedColour";
inline constexpr std::string_view kLinkPanelButtonColour =
    "linkPanel.buttonColour";
inline constexpr std::string_view kLinkPanelChosenEdgeWidthPx =
    "linkPanel.chosenEdgeWidthPx";
inline constexpr std::string_view kLinkPanelMemberEdgeWidthPx =
    "linkPanel.memberEdgeWidthPx";

// Keymap - Xuzz Core Actions (Sovereign Vortex Function Calls)
inline constexpr std::string_view kKeymapQuit        = "std:xuzz/quit";
inline constexpr std::string_view kKeymapSave        = "std:xuzz/save";
inline constexpr std::string_view kKeymapClose       = "std:xuzz/close";
inline constexpr std::string_view kKeymapNextDoc     = "std:xuzz/next_doc";
inline constexpr std::string_view kKeymapPrevDoc     = "std:xuzz/prev_doc";
inline constexpr std::string_view kKeymapDoc1        = "std:xuzz/doc_1";
inline constexpr std::string_view kKeymapDoc2        = "std:xuzz/doc_2";
inline constexpr std::string_view kKeymapDoc3        = "std:xuzz/doc_3";
inline constexpr std::string_view kKeymapDoc4        = "std:xuzz/doc_4";
inline constexpr std::string_view kKeymapDoc5        = "std:xuzz/doc_5";
inline constexpr std::string_view kKeymapDoc6        = "std:xuzz/doc_6";
inline constexpr std::string_view kKeymapDoc7        = "std:xuzz/doc_7";
inline constexpr std::string_view kKeymapDoc8        = "std:xuzz/doc_8";
inline constexpr std::string_view kKeymapDoc9        = "std:xuzz/doc_9";
inline constexpr std::string_view kKeymapBack        = "std:xuzz/back";
inline constexpr std::string_view kKeymapNewDoc      = "std:xuzz/new_doc";
inline constexpr std::string_view kKeymapForward     = "std:xuzz/forward";
inline constexpr std::string_view kKeymapOpenDoc     = "std:xuzz/open_doc";
inline constexpr std::string_view kKeymapOnionSkin   = "std:xuzz/onion_skin";
inline constexpr std::string_view kKeymapPouchToggle = "std:xuzz/pouch_toggle";
inline constexpr std::string_view kKeymapPouchToggleF2 =
    "std:xuzz/pouch_toggle_f2";
inline constexpr std::string_view kKeymapTelescopeToggle =
    "std:xuzz/telescope_toggle";
inline constexpr std::string_view kKeymapTelescopeToggleF3 =
    "std:xuzz/telescope_toggle_f3";
inline constexpr std::string_view kKeymapEvidenceCase =
    "std:xuzz/evidence_case_toggle";
inline constexpr std::string_view kKeymapTensionPhysicsToggle =
    "std:xuzz/tension_physics_toggle";
inline constexpr std::string_view kKeymapUnlockTranscopyrightF5 =
    "std:xuzz/unlock_transcopyright_f5";
inline constexpr std::string_view kKeymapUnlockTranscopyrightCtrlU =
    "std:xuzz/unlock_transcopyright_ctrl_u";
inline constexpr std::string_view kKeymapScrubForward =
    "std:xuzz/scrub_forward";
inline constexpr std::string_view kKeymapScrubBackward =
    "std:xuzz/scrub_backward";
inline constexpr std::string_view kKeymapTransclude = "std:xuzz/transclude";
inline constexpr std::string_view kKeymapXanalink   = "std:xuzz/xanalink";
inline constexpr std::string_view kKeymapCancelQuotation =
    "std:edit/cancel_quotation";
inline constexpr std::string_view kKeymapCancelLink = "std:xuzz/cancel_link";
inline constexpr std::string_view kKeymapBeams      = "std:xuzz/beams";
inline constexpr std::string_view kKeymapSworph     = "std:xuzz/sworph";
inline constexpr std::string_view kKeymapPublish    = "std:xuzz/publish";
inline constexpr std::string_view kKeymapPublicationStatus =
    "std:xuzz/publication_status";
inline constexpr std::string_view kKeymapPublicationDiscovery =
    "std:xuzz/publication_discovery";
inline constexpr std::string_view kKeymapLinkPackagePublish =
    "std:xuzz/link_package_publish";
inline constexpr std::string_view kKeymapLinksResponses =
    "std:xuzz/links_responses";
inline constexpr std::string_view kKeymapPublicationUpdates =
    "std:xuzz/publication_updates";
inline constexpr std::string_view kKeymapHistory   = "std:xuzz/history";
inline constexpr std::string_view kKeymapDelete    = "std:xuzz/delete";
inline constexpr std::string_view kKeymapPageBreak = "std:xuzz/page_break";
inline constexpr std::string_view kKeymapHypertimeMap =
    "std:xuzz/hypertime_map";
inline constexpr std::string_view kKeymapRadialMenu = "std:xuzz/radial_menu";
inline constexpr std::string_view kKeymapFormatBold = "std:xuzz/format_bold";
inline constexpr std::string_view kKeymapFormatItalic =
    "std:xuzz/format_italic";
inline constexpr std::string_view kKeymapFormatUnderline =
    "std:xuzz/format_underline";
inline constexpr std::string_view kKeymapFormatStrikethrough =
    "std:xuzz/format_strikethrough";
inline constexpr std::string_view kKeymapFormatSuperscript =
    "std:xuzz/format_superscript";
inline constexpr std::string_view kKeymapFormatSubscript =
    "std:xuzz/format_subscript";
inline constexpr std::string_view kKeymapSaveDocument =
    "std:xuzz/save_document";
inline constexpr std::string_view kKeymapExportOsmic = "std:xuzz/export_osmic";
inline constexpr std::string_view kKeymapInsertBreak = "std:xuzz/insert_break";
inline constexpr std::string_view kKeymapClearBench  = "std:xuzz/clear_bench";
inline constexpr std::string_view kKeymapQuotationToggle =
    "std:xuzz/quotation_toggle";
inline constexpr std::string_view kKeymapQuotationToggleF9 =
    "std:xuzz/quotation_toggle_f9";

// Keymap - Branch Convergence Assistant Actions
inline constexpr std::string_view kKeymapConvergenceToggle =
    "std:xuzz/convergence_toggle";
inline constexpr std::string_view kKeymapConvergenceAdoptSpan =
    "std:xuzz/convergence_adopt_span";
inline constexpr std::string_view kKeymapConvergenceRetainEditions =
    "std:xuzz/convergence_retain_editions";
inline constexpr std::string_view kKeymapConvergenceSynthesizeEdition =
    "std:xuzz/convergence_synthesize_edition";

// Keymap - Zigzag Visualizer & Pure Vortex Actions
inline constexpr std::string_view kKeymapViewModeContent1 =
    "std:ui/view_mode_content_1";
inline constexpr std::string_view kKeymapViewModeContentV =
    "std:ui/view_mode_content_v";
inline constexpr std::string_view kKeymapViewModeTopology =
    "std:ui/view_mode_topology";
inline constexpr std::string_view kKeymapViewModeTopologyT =
    "std:ui/view_mode_topology_t";
inline constexpr std::string_view kKeymapBundleExecution =
    "std:ui/bundle_execution";
inline constexpr std::string_view kKeymapBundleScope = "std:ui/bundle_scope";
inline constexpr std::string_view kKeymapBundleContract =
    "std:ui/bundle_contract";
inline constexpr std::string_view kKeymapBundleLogic  = "std:ui/bundle_logic";
inline constexpr std::string_view kKeymapBundleStdlib = "std:ui/bundle_stdlib";
inline constexpr std::string_view kKeymapBundleCycle  = "std:ui/bundle_cycle";
inline constexpr std::string_view kKeymapTogglePalette =
    "std:ui/toggle_palette";
inline constexpr std::string_view kKeymapVqlTranslateAttach =
    "std:ui/vql_translate_attach";
inline constexpr std::string_view kKeymapToggleCommandBar =
    "std:ui/toggle_command_bar";
inline constexpr std::string_view kKeymapOpenCommandBarSlash =
    "std:ui/open_command_bar_slash";
inline constexpr std::string_view kKeymapOpenCommandBarColon =
    "std:ui/open_command_bar_colon";
inline constexpr std::string_view kKeymapConfirmAction =
    "std:ui/confirm_action";
inline constexpr std::string_view kKeymapDismissOverlay =
    "std:ui/dismiss_overlay";
inline constexpr std::string_view kKeymapStepXPos = "std:nav/step_x_pos";
inline constexpr std::string_view kKeymapStepXNeg = "std:nav/step_x_neg";
inline constexpr std::string_view kKeymapStepYPos = "std:nav/step_y_pos";
inline constexpr std::string_view kKeymapStepYNeg = "std:nav/step_y_neg";
inline constexpr std::string_view kKeymapStepZPos = "std:nav/step_z_pos";
inline constexpr std::string_view kKeymapStepZNeg = "std:nav/step_z_neg";
inline constexpr std::string_view kKeymapSwapXY   = "std:ui/swap_axes";
inline constexpr std::string_view kKeymapCycleDimsForward =
    "std:ui/cycle_dims_forward";
inline constexpr std::string_view kKeymapCycleDimsBackward =
    "std:ui/cycle_dims_backward";
inline constexpr std::string_view kKeymapJumpHome = "std:nav/jump_home";
inline constexpr std::string_view kKeymapHopHead  = "std:nav/hop_head";
inline constexpr std::string_view kKeymapHopTail  = "std:nav/hop_tail";
inline constexpr std::string_view kKeymapDuplicateFocusCell =
    "std:zigzag/duplicate";
inline constexpr std::string_view kKeymapRasterizePrint =
    "std:zigzag/rasterize_print";
inline constexpr std::string_view kKeymapExportLinkPackage =
    "std:zigzag/export_link_package";
inline constexpr std::string_view kKeymapInsertCellXPos =
    "std:zigzag/insert_cell_x_pos";
inline constexpr std::string_view kKeymapInsertCellXNeg =
    "std:zigzag/insert_cell_x_neg";
inline constexpr std::string_view kKeymapInsertCellYPos =
    "std:zigzag/insert_cell_y_pos";
inline constexpr std::string_view kKeymapInsertCellYNeg =
    "std:zigzag/insert_cell_y_neg";
inline constexpr std::string_view kKeymapUnlinkXPos = "std:zigzag/unlink_x_pos";
inline constexpr std::string_view kKeymapUnlinkXNeg = "std:zigzag/unlink_x_neg";
inline constexpr std::string_view kKeymapDeleteFocusCell =
    "std:zigzag/delete_focus_cell";
inline constexpr std::string_view kKeymapDeleteFocusCellBksp =
    "std:zigzag/delete_focus_cell_bksp";
inline constexpr std::string_view kKeymapSaveStore = "std:zigzag/save_store";
// The projection-lens surface's verbs (design/sql-to-zigzag.md rev 7):
// mount/unmount a delegate under the focused filesystem cell, page the
// windowed horizon, dirty-write the source, promote to annotation, and
// pick a new source. Zigzag scope -- the same view they act on.
inline constexpr std::string_view kKeymapLensOpen = "std:zigzag/lens_open";
inline constexpr std::string_view kKeymapLensBack = "std:zigzag/lens_back";
inline constexpr std::string_view kKeymapLensNextPage =
    "std:zigzag/lens_next_page";
inline constexpr std::string_view kKeymapLensCommit = "std:zigzag/lens_commit";
inline constexpr std::string_view kKeymapLensPromote =
    "std:zigzag/lens_promote";
inline constexpr std::string_view kKeymapLensOpenSource =
    "std:zigzag/lens_open_source";

// Keymap - Xuzz Zigzag Presentation Actions
inline constexpr std::string_view kKeymapZigzagTogglePalette =
    "std:ui/zigzag_toggle_palette";
inline constexpr std::string_view kKeymapZigzagVqlTranslateAttach =
    "std:ui/zigzag_vql_translate_attach";
inline constexpr std::string_view kKeymapZigzagToggleCommandBar =
    "std:ui/zigzag_toggle_command_bar";
inline constexpr std::string_view kKeymapZigzagOpenCommandBarSlash =
    "std:ui/zigzag_open_command_bar_slash";
inline constexpr std::string_view kKeymapZigzagOpenCommandBarColon =
    "std:ui/zigzag_open_command_bar_colon";
inline constexpr std::string_view kKeymapZigzagViewModeContent =
    "std:ui/zigzag_view_mode_content";
inline constexpr std::string_view kKeymapZigzagViewModeTopology =
    "std:ui/zigzag_view_mode_topology";
inline constexpr std::string_view kKeymapZigzagBundleExecution =
    "std:ui/zigzag_bundle_execution";
inline constexpr std::string_view kKeymapZigzagBundleScope =
    "std:ui/zigzag_bundle_scope";
inline constexpr std::string_view kKeymapZigzagBundleContract =
    "std:ui/zigzag_bundle_contract";
inline constexpr std::string_view kKeymapZigzagBundleLogic =
    "std:ui/zigzag_bundle_logic";
inline constexpr std::string_view kKeymapZigzagBundleStdlib =
    "std:ui/zigzag_bundle_stdlib";
inline constexpr std::string_view kKeymapZigzagBundleCycle =
    "std:ui/zigzag_bundle_cycle";
inline constexpr std::string_view kKeymapZigzagSwapXY = "std:ui/zigzag_swap_xy";
inline constexpr std::string_view kKeymapZigzagCycleDimsForward =
    "std:ui/zigzag_cycle_dims_forward";
inline constexpr std::string_view kKeymapZigzagCycleDimsBackward =
    "std:ui/zigzag_cycle_dims_backward";
inline constexpr std::string_view kKeymapZigzagJumpHome =
    "std:nav/zigzag_jump_home";
inline constexpr std::string_view kKeymapZigzagHopHead =
    "std:nav/zigzag_hop_head";
inline constexpr std::string_view kKeymapZigzagHopTail =
    "std:nav/zigzag_hop_tail";
inline constexpr std::string_view kKeymapZigzagDuplicateCell =
    "std:zigzag/zigzag_duplicate_cell";
inline constexpr std::string_view kKeymapZigzagSaveStore =
    "std:zigzag/zigzag_save_store";
inline constexpr std::string_view kKeymapZigzagStepXPos =
    "std:nav/zigzag_step_x_pos";
inline constexpr std::string_view kKeymapZigzagStepXNeg =
    "std:nav/zigzag_step_x_neg";
inline constexpr std::string_view kKeymapZigzagStepYPos =
    "std:nav/zigzag_step_y_pos";
inline constexpr std::string_view kKeymapZigzagStepYNeg =
    "std:nav/zigzag_step_y_neg";
inline constexpr std::string_view kKeymapZigzagStepZPos =
    "std:nav/zigzag_step_z_pos";
inline constexpr std::string_view kKeymapZigzagStepZNeg =
    "std:nav/zigzag_step_z_neg";

// Keymap - Xuzz selected-link navigation. Activity Back is its own name,
// apart from kKeymapBack/kKeymapForward, which walk document microversions.
inline constexpr std::string_view kKeymapLinkNext = "std:xuzz/link_next";
inline constexpr std::string_view kKeymapLinkPrevious =
    "std:xuzz/link_previous";
inline constexpr std::string_view kKeymapLinkMemberNext =
    "std:xuzz/link_member_next";
inline constexpr std::string_view kKeymapLinkMemberPrevious =
    "std:xuzz/link_member_previous";
inline constexpr std::string_view kKeymapLinkOccurrenceNext =
    "std:xuzz/link_occurrence_next";
inline constexpr std::string_view kKeymapLinkOccurrencePrevious =
    "std:xuzz/link_occurrence_previous";
inline constexpr std::string_view kKeymapLinkCross  = "std:xuzz/link_cross";
inline constexpr std::string_view kKeymapLinkEnter  = "std:xuzz/link_enter";
inline constexpr std::string_view kKeymapLinkFollow = "std:nav/link_follow";
inline constexpr std::string_view kKeymapLeaderMode = "std:nav/leader_mode";
inline constexpr std::string_view kKeymapRestoreDismissed =
    "std:nav/restore_dismissed";
inline constexpr std::string_view kKeymapLinkOrigin  = "std:xuzz/link_origin";
inline constexpr std::string_view kKeymapLinkDismiss = "std:xuzz/link_dismiss";
inline constexpr std::string_view kKeymapOverviewToggle =
    "std:xuzz/overview_toggle";
inline constexpr std::string_view kKeymapActivityBack =
    "std:xuzz/activity_back";
inline constexpr std::string_view kKeymapActivityForward =
    "std:xuzz/activity_forward";
inline constexpr std::string_view kKeymapWalks       = "std:xuzz/walks";
inline constexpr std::string_view kKeymapLinkAddCell = "std:xuzz/link_add_cell";
inline constexpr std::string_view kKeymapLinkFinish  = "std:xuzz/link_finish";
inline constexpr std::string_view kKeymapTranscludeCellToDoc =
    "std:xuzz/transclude_cell_to_doc";
inline constexpr std::string_view kKeymapTranscludeCellToCell =
    "std:xuzz/transclude_cell_to_cell";
inline constexpr std::string_view kKeymapInsertExternRef =
    "std:xuzz/insert_extern_ref";
inline constexpr std::string_view kKeymapFocusToggle = "std:xuzz/focus_toggle";
inline constexpr std::string_view kKeymapViewXanadocs =
    "std:xuzz/view_xanadocs";
inline constexpr std::string_view kKeymapViewSlices = "std:xuzz/view_slices";
inline constexpr std::string_view kKeymapViewBoth   = "std:xuzz/view_both";
// Caret movement and editing: the document pane's own keys.
inline constexpr std::string_view kKeymapCaretLeft  = "std:edit/caret_left";
inline constexpr std::string_view kKeymapCaretRight = "std:edit/caret_right";
inline constexpr std::string_view kKeymapCaretUp    = "std:edit/caret_up";
inline constexpr std::string_view kKeymapCaretDown  = "std:edit/caret_down";
inline constexpr std::string_view kKeymapCaretWordLeft =
    "std:edit/caret_word_left";
inline constexpr std::string_view kKeymapCaretWordRight =
    "std:edit/caret_word_right";
inline constexpr std::string_view kKeymapCaretLineStart =
    "std:edit/caret_line_start";
inline constexpr std::string_view kKeymapCaretLineEnd =
    "std:edit/caret_line_end";
inline constexpr std::string_view kKeymapCaretDocStart =
    "std:edit/caret_doc_start";
inline constexpr std::string_view kKeymapCaretDocEnd = "std:edit/caret_doc_end";
inline constexpr std::string_view kKeymapSelectLeft  = "std:edit/select_left";
inline constexpr std::string_view kKeymapSelectRight = "std:edit/select_right";
inline constexpr std::string_view kKeymapSelectUp    = "std:edit/select_up";
inline constexpr std::string_view kKeymapSelectDown  = "std:edit/select_down";
inline constexpr std::string_view kKeymapSelectWordLeft =
    "std:edit/select_word_left";
inline constexpr std::string_view kKeymapSelectWordRight =
    "std:edit/select_word_right";
inline constexpr std::string_view kKeymapSelectLineStart =
    "std:edit/select_line_start";
inline constexpr std::string_view kKeymapSelectLineEnd =
    "std:edit/select_line_end";
inline constexpr std::string_view kKeymapNewline = "std:edit/newline";
inline constexpr std::string_view kKeymapDeleteForward =
    "std:edit/delete_forward";
inline constexpr std::string_view kKeymapNewSlice = "std:xuzz/new_slice";
inline constexpr std::string_view kKeymapNewSliceInStore =
    "std:xuzz/new_slice_in_store";
inline constexpr std::string_view kKeymapPouchDrop = "std:xuzz/pouch_drop";
inline constexpr std::string_view kKeymapPouchDropToLinkLeft =
    "std:xuzz/pouch_drop_to_link_left";
inline constexpr std::string_view kKeymapPouchDropToLinkRight =
    "std:xuzz/pouch_drop_to_link_right";
inline constexpr std::string_view kKeymapPouchDropNotes =
    "std:xuzz/pouch_drop_notes";
inline constexpr std::string_view kKeymapPouchDropScratch =
    "std:xuzz/pouch_drop_scratch";
inline constexpr std::string_view kKeymapPouchDropLeft =
    "std:xuzz/pouch_drop_left";
inline constexpr std::string_view kKeymapPouchDropRight =
    "std:xuzz/pouch_drop_right";
inline constexpr std::string_view kKeymapForgeClasp = "std:xuzz/forge_clasp";
inline constexpr std::string_view kKeymapEditCell   = "std:zigzag/edit_cell";
inline constexpr std::string_view kKeymapMarkCell   = "std:zigzag/mark_cell";
inline constexpr std::string_view kKeymapLinkMarkedXPos =
    "std:zigzag/link_marked_x_pos";
inline constexpr std::string_view kKeymapLinkMarkedXNeg =
    "std:zigzag/link_marked_x_neg";

// Pouches
inline constexpr std::string_view kPouchZoneToLinkLeft  = "zone.to_link_left";
inline constexpr std::string_view kPouchZoneToLinkRight = "zone.to_link_right";
inline constexpr std::string_view kPouchZoneNotes       = "zone.notes";
inline constexpr std::string_view kPouchZoneScratch     = "zone.scratch";
} // namespace settings

using CellValue = std::variant<double, std::int64_t, bool, std::string>;

/// The inclusive integer range a schema type accepts; a bound it does not state
/// is absent (never a sentinel). Only an integer type reads it.
struct IntegerBounds {
  std::optional<std::int64_t> min;
  std::optional<std::int64_t> max;
  bool operator==(const IntegerBounds &) const = default;
};

struct SettingSchemaShape {
  std::vector<std::string> expectedTypes;
  std::vector<CellValue> defaultValues;
  /// One entry per expected type, or fewer: a type past the end is unbounded.
  std::vector<IntegerBounds> bounds;
};

struct SettingSchema {
  std::vector<SettingSchemaShape> alternatives;
};

struct SettingValue {
  std::vector<CellValue> elements;
  std::vector<zigzag::CellRef> valueCells;

  // Every std::get below is guarded by the holds_alternative check
  // immediately preceding it, so bad_variant_access can never actually
  // fire; only std::stod's already-caught throw could otherwise escape.
  // NOLINTNEXTLINE(bugprone-exception-escape)
  [[nodiscard]] double asDouble(const std::size_t idx = 0,
                                const double fallback = 0.0) const noexcept {
    if (idx >= elements.size()) {
      return fallback;
    }
    const auto &el = elements[idx];
    if (std::holds_alternative<double>(el)) {
      return std::get<double>(el);
    }
    if (std::holds_alternative<std::int64_t>(el)) {
      return static_cast<double>(std::get<std::int64_t>(el));
    }
    if (std::holds_alternative<bool>(el)) {
      return std::get<bool>(el) ? 1.0 : 0.0;
    }
    if (std::holds_alternative<std::string>(el)) {
      try {
        return std::stod(std::get<std::string>(el));
      } catch (...) {
        return fallback;
      }
    }
    return fallback;
  }

  // Every std::get below is guarded by the holds_alternative check
  // immediately preceding it, so bad_variant_access can never actually
  // fire; only std::stoll's already-caught throw could otherwise escape.
  [[nodiscard]] std::int64_t
  asInt64(const std::size_t idx       = 0, // NOLINT(bugprone-exception-escape)
          const std::int64_t fallback = 0) const noexcept {
    if (idx >= elements.size()) {
      return fallback;
    }
    const auto &el = elements[idx];
    if (std::holds_alternative<std::int64_t>(el)) {
      return std::get<std::int64_t>(el);
    }
    if (std::holds_alternative<double>(el)) {
      return static_cast<std::int64_t>(std::get<double>(el));
    }
    if (std::holds_alternative<bool>(el)) {
      return std::get<bool>(el) ? 1 : 0;
    }
    if (std::holds_alternative<std::string>(el)) {
      try {
        return std::stoll(std::get<std::string>(el));
      } catch (...) {
        return fallback;
      }
    }
    return fallback;
  }

  // Every std::get below is guarded by the holds_alternative check
  // immediately preceding it, so bad_variant_access can never actually fire.
  // NOLINTNEXTLINE(bugprone-exception-escape)
  [[nodiscard]] bool asBool(const std::size_t idx = 0,
                            const bool fallback   = false) const noexcept {
    if (idx >= elements.size()) {
      return fallback;
    }
    const auto &el = elements[idx];
    if (std::holds_alternative<bool>(el)) {
      return std::get<bool>(el);
    }
    if (std::holds_alternative<std::int64_t>(el)) {
      return std::get<std::int64_t>(el) != 0;
    }
    if (std::holds_alternative<double>(el)) {
      return std::get<double>(el) != 0.0;
    }
    if (std::holds_alternative<std::string>(el)) {
      return std::get<std::string>(el) == "true" ||
             std::get<std::string>(el) == "1";
    }
    return fallback;
  }

  [[nodiscard]] std::string
  asString(const std::size_t idx           = 0,
           const std::string_view fallback = "") const {
    if (idx >= elements.size()) {
      return std::string{fallback};
    }
    const auto &el = elements[idx];
    if (std::holds_alternative<std::string>(el)) {
      return std::get<std::string>(el);
    }
    if (std::holds_alternative<bool>(el)) {
      return std::get<bool>(el) ? "true" : "false";
    }
    if (std::holds_alternative<std::int64_t>(el)) {
      return std::to_string(std::get<std::int64_t>(el));
    }
    if (std::holds_alternative<double>(el)) {
      const double d = std::get<double>(el);
      if (d == static_cast<double>(static_cast<std::int64_t>(d))) {
        return std::to_string(static_cast<std::int64_t>(d));
      }
      return std::to_string(d);
    }
    return std::string{fallback};
  }
};

struct SettingEntry {
  std::string name;
  /// Where the setting hangs in the group tree, read from the group cells.
  std::vector<std::string> groupPath;
  /// The setting's own name inside its group (its clone's text), without the
  /// path that `name` carries for dotted settings.
  std::string leafName;
  /// Cell arguments, in rank order along d.args; empty for most settings.
  std::vector<std::string> args;
  std::string notes;
  SettingSchema schema;
  SettingValue value;
  zigzag::CellRef nameCell{zigzag::noCell};
  zigzag::CellRef cloneCell{zigzag::noCell};
  bool isValid{true};
  std::string validationError;
};

struct SettingGroup {
  std::string name;
  zigzag::CellRef groupCell{zigzag::noCell};
  std::vector<std::string> memberSettingNames;
  std::vector<SettingGroup> childSubgroups;
};

struct SettingSpec {
  std::string name;
  std::string notes;
  std::vector<SettingSchemaShape> schemas;
  /// When set, the setting lives in exactly this group path (empty: outside
  /// every group) and `name` is its leaf taken verbatim; a `.` in it is a
  /// character of the name, not a group separator. When unset, `name` is split
  /// on `.` into groups, as the shipped defaults are written.
  std::optional<std::vector<std::string>> groupPath;
  /// Cell arguments, minted as cells on d.args from the setting.
  std::vector<std::string> args;
};

class SystemStoreModel {
public:
  [[nodiscard]] static SystemStoreModel
  fromStore(const Store &store,
            std::optional<MicroversionId> version = std::nullopt);

  template <typename ManifoldT>
  [[nodiscard]] static SystemStoreModel
  fromManifold(const ManifoldT &manifold,
               std::optional<zigzag::CellRef> homeCell = std::nullopt,
               const SpanReader *reader                = nullptr);

  [[nodiscard]] bool isValid() const noexcept { return isValid_; }
  [[nodiscard]] const std::string &validationError() const noexcept {
    return error_;
  }
  [[nodiscard]] const std::string &storeDescription() const noexcept {
    return storeDesc_;
  }
  [[nodiscard]] const std::vector<SettingGroup> &groups() const noexcept {
    return groups_;
  }
  [[nodiscard]] const std::vector<SettingEntry> &settings() const noexcept {
    return settings_;
  }
  [[nodiscard]] gleditor::cpp26::optional<const SettingEntry &>
  find(std::string_view name) const noexcept;
  /// The setting @p leaf inside exactly @p groupPath; unlike find() it cannot
  /// be fooled by a name that spells the same as another setting's path.
  [[nodiscard]] gleditor::cpp26::optional<const SettingEntry &>
  findIn(std::span<const std::string> groupPath,
         std::string_view leaf) const noexcept;

  // Generic value queries
  [[nodiscard]] double getDouble(std::string_view name,
                                 double fallback = 0.0) const;
  [[nodiscard]] std::int64_t getInt64(std::string_view name,
                                      std::int64_t fallback = 0) const;
  [[nodiscard]] bool getBool(std::string_view name,
                             bool fallback = false) const;
  [[nodiscard]] std::string getString(std::string_view name,
                                      std::string_view fallback = "") const;
  [[nodiscard]] std::vector<CellValue> getValues(std::string_view name) const;
  [[nodiscard]] std::vector<double> getDoubleList(std::string_view name) const;
  [[nodiscard]] std::vector<std::int64_t>
  getInt64List(std::string_view name) const;
  [[nodiscard]] std::vector<std::string>
  getStringList(std::string_view name) const;

  // Validation. A write is checked against the schema's integer bounds; a read
  // is not (see fromManifold), so one out-of-range value a hand edit left
  // behind costs its own row, which its consumer refuses, not the whole store.
  [[nodiscard]] static bool validate(const SettingSchema &schema,
                                     std::span<const CellValue> values,
                                     std::string *errOut = nullptr);
  [[nodiscard]] static bool validate(const SettingSchema &schema,
                                     const SettingValue &val,
                                     std::string *errOut = nullptr);

  // Updates & Reset
  static MicroversionId updateSetting(Store &store,
                                      std::optional<MicroversionId> parent,
                                      std::string_view name,
                                      std::span<const CellValue> values);

  static MicroversionId updateEntry(Store &store, MicroversionId version,
                                    const SettingEntry &entry,
                                    std::span<const CellValue> values);

  static MicroversionId resetToDefault(Store &store,
                                       std::optional<MicroversionId> parent,
                                       std::string_view name);

private:
  bool isValid_{true};
  std::string error_;
  std::string storeDesc_;
  std::vector<SettingGroup> groups_;
  std::vector<SettingEntry> settings_;
};

[[nodiscard]] std::vector<CellValue> getSetting(const Store &store,
                                                std::string_view name);

MicroversionId setSetting(Store &store, std::optional<MicroversionId> parent,
                          std::string_view name,
                          std::span<const CellValue> values);

template <typename... Args>
MicroversionId setSetting(Store &store, std::optional<MicroversionId> parent,
                          std::string_view name, Args &&...args) {
  std::vector<CellValue> vals;
  vals.reserve(sizeof...(args));
  (vals.emplace_back(std::forward<Args>(args)), ...);
  return setSetting(store, parent, name, std::span<const CellValue>{vals});
}

/// setSetting for the setting @p leaf of exactly @p groupPath.
MicroversionId setSettingIn(Store &store, std::optional<MicroversionId> parent,
                            std::span<const std::string> groupPath,
                            std::string_view leaf, const CellValue &value);

MicroversionId resetSettingToDefault(Store &store,
                                     std::optional<MicroversionId> parent,
                                     std::string_view name);

MicroversionId initializeSystemStoreGenesis(
    Store &store, SystemDocKind kind,
    std::optional<MicroversionId> parent = std::nullopt);

MicroversionId ensureSetting(Store &store, std::optional<MicroversionId> parent,
                             const SettingSpec &spec);

MicroversionId ensureAllSettings(Store &store,
                                 std::optional<MicroversionId> parent,
                                 SystemDocKind kind);
MicroversionId ensureAllSettings(Store &store, SystemDocKind kind);

void initializeSystemStore(Store &store, SystemDocKind kind);

[[nodiscard]] std::vector<SettingSpec> defaultSettingSpecs(SystemDocKind kind);

/// Keyboard scopes a key binding can be confined to (gleditor::Command::scope):
/// the pane that has the keyboard.
inline constexpr std::string_view kKeyScopeDocument = "document";
inline constexpr std::string_view kKeyScopeZigzag   = "zigzag";

/**
 * @brief The scope @p action's binding is live in; empty for anywhere.
 *
 * ZigZag's bare-key set (std:nav/\*, std:ui/\*, std:zigzag/\*) steps, edits and
 * cycles cells with the arrows, letters and Space a document needs for text,
 * so in xuzz it only reaches the keyboard while ZigZag has it. Its
 * Alt-prefixed zigzag_* twins are how a reader in a document reaches ZigZag,
 * and are live anywhere. std:edit/\* is caret movement, a document's.
 */
[[nodiscard]] std::string_view keymapScope(std::string_view action);

[[nodiscard]] std::string_view canonicalKeymapAction(std::string_view action);
[[nodiscard]] std::string_view legacyKeymapAction(std::string_view action);

namespace settings {
inline constexpr std::string_view kModalGlobalCommands =
    "input.modalGlobalCommands";
}

/**
 * @class KeymapShapeUnreadable
 * @brief Thrown for a keymap store written before call arguments were cells.
 *
 * Refused by name like the other store formats: an old keymap may spell a
 * binding's arguments inside its name, and reading that as a plain action
 * would bind a key to something that no longer dispatches.
 */
class KeymapShapeUnreadable : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

/// Throws KeymapShapeUnreadable when @p store is a keymap whose dimensions
/// resolve but which has no d.args. A store whose names cannot be read at all
/// (another permascroll) is left alone: that is not an old shape.
void requireKeymapShape(const Store &store);

struct KeymapConfig {
  std::vector<std::string> modalGlobalCommands{"std:xuzz/quit"};
  /// Action name and key combination. Macros are not here: they are the
  /// members of the keymap's `macro` group, loaded by the Vortex host.
  std::vector<std::pair<std::string, std::string>> bindings;
  /// The arguments of the bindings that have any, by action name.
  std::unordered_map<std::string, std::vector<std::string>> arguments;
  [[nodiscard]] std::optional<std::string>
  bindingFor(std::string_view action) const;

  [[nodiscard]] static KeymapConfig fromStore(const Store &store);
};

struct SettingsConfig {
  float fontSize{16.0F};
  std::string fontFamily{"Monospace"};
  float lineHeight{1.4F};
  std::string theme{"system"};
  std::uint32_t autoSaveSeconds{5};
  std::vector<double> themeBackgroundRgb{0.1, 0.1, 0.1};
  std::uint32_t pagePaperColour{0xFFFFFFFFU};
  std::uint32_t pageInkColour{0x000000FFU};

  [[nodiscard]] static SettingsConfig fromStore(const Store &store);
};

enum class ToastAnchor : std::uint8_t {
  TopRight,
  TopLeft,
  BottomRight,
  BottomLeft,
  TopCenter
};

enum class PouchDock : std::uint8_t { Left, Right };

struct PhysicsConfig {
  float kRepel{4500.0F};
  float kPlane{14.0F};
  float kAlign{28.0F};
  float kTier{12.0F};
  float kDamping{7.5F};
  float backgroundDepthZ{-40.0F};
  float defaultGap{8.0F};
  float settleVelocityThreshold{0.02F};
  float maxForce{10000.0F};
  float maxVelocity{1000.0F};
  float timeStep{0.016F};

  [[nodiscard]] TensionParams toTensionParams() const noexcept {
    return TensionParams{
        .kRepel                  = kRepel,
        .kPlane                  = kPlane,
        .kAlign                  = kAlign,
        .kTier                   = kTier,
        .kDamping                = kDamping,
        .backgroundDepthZ        = backgroundDepthZ,
        .defaultGap              = defaultGap,
        .settleVelocityThreshold = settleVelocityThreshold,
        .maxForce                = maxForce,
        .maxVelocity             = maxVelocity,
        .timeStep                = timeStep,
    };
  }

  [[nodiscard]] static PhysicsConfig
  fromTensionParams(const TensionParams &tp) noexcept {
    return PhysicsConfig{
        .kRepel                  = tp.kRepel,
        .kPlane                  = tp.kPlane,
        .kAlign                  = tp.kAlign,
        .kTier                   = tp.kTier,
        .kDamping                = tp.kDamping,
        .backgroundDepthZ        = tp.backgroundDepthZ,
        .defaultGap              = tp.defaultGap,
        .settleVelocityThreshold = tp.settleVelocityThreshold,
        .maxForce                = tp.maxForce,
        .maxVelocity             = tp.maxVelocity,
        .timeStep                = tp.timeStep,
    };
  }
};

struct BeamConfig {
  float connectorWidthOfLine{0.40F};
  float gutterMinimumWidthOfLine{0.30F};
  float bracketWidthOfLine{0.10F};
  float bracketInkShare{0.60F};
  float anchorReachSeconds{0.25F};
  bool anchorReducedMotion{false};
  float curveHandleShare{0.3F}, curveWeight{1.F}, gatheringShare{0.32F};
  float inactiveLinkAlpha{0.70F};
  std::size_t curveSegments{32};
  std::size_t bandStrandLimit{7};
  float bandStrandPitch{2.2F};
  float bandFillAlpha{0.85F};
  float stubWidthOfBeam{1.35F};
  float stubMinOfLine{0.9F};
  float marginKerf{0.04F};
  float bypassDepthPerDoc{-20.0F};
  float bypassDepthLimit{-120.0F};
  bool loomBundlingEnabled{true};
  float loomAlpha{0.35F};
  float loomHoverAlpha{1.0F};
  /// Deterministic per-beam Z nudge amplitude, so beams that cross in screen
  /// space rarely land at exactly the same depth. See xanadu::linkZJitter().
  float zFightJitterAmplitude{0.6F};
  /// Z boost for the active/selected link's beam, kept well clear of
  /// zFightJitterAmplitude so the selected beam always renders in front.
  float activeZBoost{4.0F};
};

/// Presentation policy for Zigzag's content and topology projections.
struct ZigzagPresentationConfig {
  float cellHorizontalPaddingPx{8.0F};
  float cellVerticalPaddingPx{6.0F};
  float cellBandGapPx{4.0F};
  float contentMaxWidthPx{260.0F};
  float topologyMaxWidthPx{140.0F};
  float rankClearancePx{24.0F};
  float hudHorizontalPaddingPx{16.0F};
  float hudVerticalPaddingPx{8.0F};
  float hudColumnGapPx{8.0F};
  float connectionBeamWidthPx{4.0F};
  /// Smallest on-screen height, in screen pixels, of a line of card text in
  /// a presentation embedded beside a page. Below it the presentation is
  /// scaled up; zero leaves it at the page's own scale.
  float minReadableTextPx{14.0F};

  // A byte-wise memcmp is unsafe here: +0.0F and -0.0F compare equal but
  // have different bit patterns, so field-wise == is the correct notion of
  // equality for a struct of floats.
  bool operator==(const ZigzagPresentationConfig &other) const noexcept {
    return cellHorizontalPaddingPx == other.cellHorizontalPaddingPx &&
           cellVerticalPaddingPx == other.cellVerticalPaddingPx &&
           cellBandGapPx == other.cellBandGapPx &&
           contentMaxWidthPx == other.contentMaxWidthPx &&
           topologyMaxWidthPx == other.topologyMaxWidthPx &&
           rankClearancePx == other.rankClearancePx &&
           hudHorizontalPaddingPx == other.hudHorizontalPaddingPx &&
           hudVerticalPaddingPx == other.hudVerticalPaddingPx &&
           hudColumnGapPx == other.hudColumnGapPx &&
           connectionBeamWidthPx == other.connectionBeamWidthPx &&
           minReadableTextPx == other.minReadableTextPx;
  }
};

struct LayoutConfig {
  std::uint32_t columns{2};
  float pageWidthPx{800.0F};
  float pageHeightPx{1000.0F};
  ToastAnchor toastAnchor{ToastAnchor::TopRight};
  float toastOffsetX{24.0F};
  float toastOffsetY{48.0F};
  PouchDock pouchDock{PouchDock::Right};
  float documentSpacingX{70.0F};
  /// See settings::kReadableTextPx. Zero keeps the old whole-page framing.
  float readableTextPx{16.0F};
  bool transclusionPrisms{true};
  bool transclusionLoom{true};
  bool xanalinkRibbons{true};
  PhysicsConfig physics{};
  BeamConfig beams{};
  ZigzagPresentationConfig zigzag{};
  BridgeRuntimeConfig bridge{};

  [[nodiscard]] static LayoutConfig fromStore(const Store &store);
};

/**
 * @brief The overview panel: the whole scene condensed into a corner, with
 *        the camera's view outlined on it.
 *
 * The companion of reading-first framing (LayoutConfig::readableTextPx): the
 * camera stays where text can be read, and this shows what lies around it.
 * Defaults here are the ones defaultSettingSpecs() seeds system://ui with.
 */
struct OverviewConfig {
  bool visible{true};
  float widthPx{220.0F};
  float heightPx{160.0F};
  /// Gap from the window's left edge.
  float leftPx{16.0F};
  /// Gap from the window's bottom edge, clear of a status line.
  float bottomPx{56.0F};
  std::uint32_t backgroundColour{0x0F172AE0U};
  std::uint32_t pageColour{0xCBD5E1FFU};
  /// The outline of what the camera shows.
  std::uint32_t viewportColour{0xFACC15FFU};
  /// The selected link's chosen places and the focused ZigZag card.
  std::uint32_t markColour{0xF472B6FFU};

  bool operator==(const OverviewConfig &) const = default;
};

/**
 * @brief How the selected-link panel looks
 *        (design/ui/prototypes/link-context.md).
 *
 * The defaults here are the ones defaultSettingSpecs() seeds system://ui
 * with, so the two cannot drift.
 */
struct LinkPanelConfig {
  /// Named typography role, empty for label, or a legacy font description.
  std::string font{"label"};
  std::uint16_t maxLines{3};
  float maxWidthShare{0.9F};
  float maxHeightShare{1.0F};
  float dockMaxHeightShare{0.65F};
  /// Gap between the panel and the window's right edge.
  float marginPx{16.0F};
  /// Gap between the panel and the window's top edge: clear of the document
  /// tab bar, which the panel must not cover.
  float topPx{44.0F};
  float paddingPx{10.0F};
  float lineGapPx{4.0F};
  std::uint32_t backgroundColour{0x1E293BE6U};
  std::uint32_t textColour{0xE2E8F0FFU};
  /// Unset cursors, members not in view, and the origin line.
  std::uint32_t mutedColour{0x94A3B8FFU};
  /// Behind the panel's buttons.
  std::uint32_t buttonColour{0x334155FFU};
  /// Same-hue edge width for the active chosen occurrence, in pixels.
  float chosenEdgeWidthPx{2.5F};
  /// Same-hue edge width for secondary occurrences, in pixels.
  float memberEdgeWidthPx{1.0F};

  bool operator==(const LinkPanelConfig &) const = default;
};

/// Logical widths preserve the original dock sizes; safe-area shares bound
/// growth when typography needs more room.
struct PouchPanelConfig {
  float widthPx{320.0F};
  float maxWidthShare{0.9F};
  float maxHeightShare{1.0F};
  bool operator==(const PouchPanelConfig &) const = default;
};
struct StorePanelConfig {
  float widthPx{340.0F};
  float maxWidthShare{0.9F};
  float maxHeightShare{1.0F};
  bool operator==(const StorePanelConfig &) const = default;
};

/// Preferred logical size; shares constrain modal bounds to the safe area.
struct ModalPresentationConfig {
  float widthPx{840.0F};
  float heightPx{560.0F};
  float maxWidthShare{0.95F};
  float maxHeightShare{0.95F};
  bool operator==(const ModalPresentationConfig &) const = default;
};

/// Floating card presentation; font metrics can grow the preferred height.
struct WorldCardConfig {
  float widthPx{200.0F};
  float heightPx{180.0F};
  float maxWidthShare{0.9F};
  float maxHeightShare{0.9F};
  std::uint16_t maxLines{3};
  bool operator==(const WorldCardConfig &) const = default;
};

/// Temporary quotation feedback: a fine tendril rather than a persistent prism.
struct QuotationTetherConfig {
  float rootWidthPx{4.5F}, tipWidthPx{1.0F};
  float sagPx{40.0F}, sagShare{.18F};
  float pointerRadiusPx{6.0F}, pointerGapPx{2.0F};
  float texturePeriodPx{24.0F}, textureStrength{.25F};
  std::uint32_t colour{0xDDB441DC};
  bool reducedMotion{false};
  bool operator==(const QuotationTetherConfig &) const = default;
};

struct UIConfig {
  float uiScale{1.0F}, uiFontScale{1.0F};
  float uiSafeMarginShare{gleditor::ui::kSafeMarginShare};
  gleditor::ui::Theme uiTheme;
  bool tabBarVisible{true};
  bool statusBarVisible{true};
  bool hypertimeMapVisible{false};
  std::string notificationPosition{"top-right"};
  std::uint32_t notificationDurationMs{3000};
  gleditor::RadialConfig radialMenu;
  LinkPanelConfig linkPanel;
  OverviewConfig overview;
  PouchPanelConfig pouchPanel;
  StorePanelConfig storePanel;
  WorldCardConfig satelloidCard;
  WorldCardConfig tetherCard{190.0F, 88.0F};
  QuotationTetherConfig tether;
  WorldCardConfig hullCard{260.0F, 46.0F};
  ModalPresentationConfig quotationModal;
  ModalPresentationConfig evidenceModal{840.0F, 720.0F, 0.95F, 0.9F};
  ModalPresentationConfig telescopeModal{860.0F, 560.0F};
  ModalPresentationConfig hypertimeModal{640.0F, 460.0F};

  UIConfig();
  [[nodiscard]] static UIConfig fromStore(const Store &store);
};

struct DropZoneSpec {
  std::optional<zigzag::CellRef> cell;
  std::string id;
  std::string label{"Notes"};
  std::uint32_t auraColor{0x06B6D4FFU};
  float heightWeight{1.0F};
};

struct PouchConfig {
  std::vector<DropZoneSpec> zones;

  [[nodiscard]] static PouchConfig fromStore(const Store &store);
};

/**
 * @brief Add or ensure a drop zone setting on d.vars in a system store (§5.8).
 */
MicroversionId addPouchZone(Store &store, std::optional<MicroversionId> parent,
                            const DropZoneSpec &spec,
                            std::optional<zigzag::CellRef> *cellOut = nullptr);

} // namespace xanadu

#endif // XUDU_SYSTEM_DOCS_H
