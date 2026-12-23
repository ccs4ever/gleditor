/**
 * @file interaction_limits.hpp
 * @brief The bounds of the view layer, the link browser and the collaborator
 *        overlay as `system://settings` rows, and the snapshot their readers
 *        consult (design/projects/limits-as-settings.md §1.9, card L7).
 *
 * Standard library only, so `view/transductive_view.hpp`, `overlay.hpp`,
 * `link_discovery.hpp`, `link_navigation.hpp`, `anchor_lanes.hpp`,
 * `shallow_alignment.cpp` and `ui/xanadoc/collaborator_overlay.cpp` can include
 * it and `limits.hpp` can compose its tables.
 *
 * These are bounds a person can meet on screen (a margin with more anchors
 * than lanes, more collaborators than nameplates) or a walk a malformed rank
 * can make long. None is a format or a protocol, and none changes what is
 * stored. Each is read where it is checked, so an edit applies to the next
 * frame or the next call; an object that was handed an explicit value by its
 * caller (`setMaxPublicOverlays`, a `params.candidates`) keeps it.
 *
 * `view.transductive.*` bound a walk over a rank that a malformed or cyclic
 * store could make endless; they are finite, sixteen times the default at
 * most. The presentation rows are bounded by sixteen times the default as
 * well, so no setting can make a frame unboundedly large.
 */
#ifndef COMMON_XANADU_INTERACTION_LIMITS_HPP
#define COMMON_XANADU_INTERACTION_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/live_limits.hpp"

namespace xanadu {

/// The keys of the interaction rows, each written once and used by both the
/// row and the refusal that names it.
namespace interaction_key {
inline constexpr std::string_view viewSteps = "view.transductive.max_steps";
inline constexpr std::string_view viewStepsPerRank =
    "view.transductive.max_steps_per_rank";

inline constexpr std::string_view publicOverlays =
    "link.overlay.max_public_overlays";
inline constexpr std::string_view publicPackages =
    "link.discovery.max_public_packages";
inline constexpr std::string_view dismissed   = "link.navigation.max_dismissed";
inline constexpr std::string_view marginLanes = "link.margin.max_lanes";
inline constexpr std::string_view alignmentCandidates =
    "link.alignment.max_candidates";

inline constexpr std::string_view collaboratorsVisible =
    "ui.collaborator.max_visible";
inline constexpr std::string_view collaboratorLifetime =
    "ui.collaborator.lifetime_ms";

inline constexpr std::string_view readerChoices = "link.reader.max_choices";
inline constexpr std::string_view readerMembers =
    "link.reader.max_enabled_members";
inline constexpr std::string_view readerBytes =
    "link.reader.max_preferences_bytes";

inline constexpr std::string_view hostSolutions = "ui.query.max_solutions";
inline constexpr std::string_view duplicatePromoteOps =
    "ui.duplicate.max_promote_ops";

inline constexpr std::string_view agentDefaultTurns =
    "vagent.run.default_turns";
} // namespace interaction_key

/// How far a transductive view walks one rank.
struct ViewLimits {
  std::size_t maxSteps{100'000};
  std::size_t maxStepsPerRank{100'000};
  bool operator==(const ViewLimits &) const = default;
};

/// What the link browser shows and remembers.
struct LinkLimits {
  std::size_t maxPublicOverlays{10};
  std::size_t maxPublicPackages{10};
  std::size_t maxDismissed{5};
  std::uint32_t maxMarginLanes{4};
  std::size_t maxAlignmentCandidates{129};
  bool operator==(const LinkLimits &) const = default;
};

/// What the collaborator overlay draws.
struct CollaboratorLimits {
  std::size_t maxVisible{16};
  std::uint32_t lifetimeMs{15'000};
  bool operator==(const CollaboratorLimits &) const = default;
};

inline constexpr std::array kViewLimitRows{
    limitRow<&ViewLimits::maxSteps>(
        interaction_key::viewSteps, "steps",
        "cells a transductive view walks along one rank before it stops, so "
        "a cyclic or malformed rank cannot hold the frame",
        "read at each walk; a setting cannot exceed sixteen times the "
        "default",
        hostileBounds(100'000)),
    limitRow<&ViewLimits::maxStepsPerRank>(
        interaction_key::viewStepsPerRank, "steps",
        "cells a union of ranks walks along each rank before it stops",
        "read at each walk; a setting cannot exceed sixteen times the "
        "default",
        hostileBounds(100'000)),
};

inline constexpr std::array kLinkLimitRows{
    limitRow<&LinkLimits::maxPublicOverlays>(
        interaction_key::publicOverlays, "overlays",
        "public overlays a document shows beside the ones its reader "
        "follows; the rest are left out of the list",
        "read at each composition", hostileBounds(10)),
    limitRow<&LinkLimits::maxPublicPackages>(
        interaction_key::publicPackages, "packages",
        "public link packages the link browser offers for one document; "
        "the rest are left out of the list",
        "read at each discovery", hostileBounds(10)),
    limitRow<&LinkLimits::maxDismissed>(
        interaction_key::dismissed, "links",
        "dismissed links the navigator remembers, so a dismissal can be "
        "stepped back; the oldest is forgotten first",
        "read at each dismissal", hostileBounds(5)),
    limitRow<&LinkLimits::maxMarginLanes>(
        interaction_key::marginLanes, "lanes",
        "lanes a margin of anchors is divided into; more anchors than lanes "
        "share a lane",
        "read at each frame", hostileBounds(4)),
    limitRow<&LinkLimits::maxAlignmentCandidates>(
        interaction_key::alignmentCandidates, "candidates",
        "candidate alignments one shallow-alignment search may try; a "
        "request for more is refused as invalid",
        "read at each search", hostileBounds(129, 129, 3)),
};

inline constexpr std::array kCollaboratorLimitRows{
    limitRow<&CollaboratorLimits::maxVisible>(
        interaction_key::collaboratorsVisible, "nameplates",
        "collaborator nameplates drawn at once; a collaborator past it is "
        "still present but not drawn",
        "read at each frame", hostileBounds(16)),
    limitRow<&CollaboratorLimits::lifetimeMs>(
        interaction_key::collaboratorLifetime, "milliseconds",
        "how long a collaborator stays shown after their last sign of "
        "activity before the nameplate is removed",
        "read at each frame", {.max = kDurationCeilingMs}),
};

/// The reader's own preferences file of enabled link packages.
struct ReaderLimits {
  std::size_t maxChoices{128};
  std::size_t maxEnabledMembers{4096};
  std::size_t maxPreferencesBytes{64 * 1024};
  bool operator==(const ReaderLimits &) const = default;
};

/// Bounds of what the interactive host runs for the person at the keyboard.
struct HostLimits {
  std::size_t maxSolutions{50};
  std::uint32_t maxPromoteOps{1000};
  bool operator==(const HostLimits &) const = default;
};

/// What a `vagent run` does when `--turns` is not given.
struct AgentRunLimits {
  std::uint64_t defaultTurns{100'000};
  bool operator==(const AgentRunLimits &) const = default;
};

inline constexpr std::array kReaderLimitRows{
    limitRow<&ReaderLimits::maxChoices>(
        interaction_key::readerChoices, "packages",
        "link packages the reader has made a choice about; a choice past it "
        "is refused, and a preferences file holding more than a lowered row "
        "stops opening, with the file kept as it is",
        "read at each choice and when the file is opened", hostileBounds(128)),
    limitRow<&ReaderLimits::maxEnabledMembers>(
        interaction_key::readerMembers, "anchors",
        "link anchors the enabled packages may hold in all; enabling a "
        "package past it is refused",
        "read at each choice", hostileBounds(4096)),
    limitRow<&ReaderLimits::maxPreferencesBytes>(
        interaction_key::readerBytes, "bytes",
        "size of the reader's preferences file; a larger file stops opening "
        "and is kept as it is",
        "read when the file is opened", hostileBounds(64 * 1024)),
};

inline constexpr std::array kHostLimitRows{
    limitRow<&HostLimits::maxSolutions>(
        interaction_key::hostSolutions, "solutions",
        "solutions the interactive host returns for a logic query typed at "
        "it, when the caller names no count",
        "read at each query", hostileBounds(50)),
    limitRow<&HostLimits::maxPromoteOps>(
        interaction_key::duplicatePromoteOps, "operations",
        "operations one duplicate of an ephemeral cell may promote into the "
        "store; a larger one is refused",
        "read at each duplicate", hostileBounds(1000)),
};

inline constexpr std::array kAgentRunLimitRows{
    limitRow<&AgentRunLimits::defaultTurns>(
        interaction_key::agentDefaultTurns, "turns",
        "turns a vagent run takes before it stops when --turns is not given",
        "read when the command starts",
        LimitBounds{.min = 1, .max = 1'000'000'000}),
};

/// Every interaction limit in force for the process.
struct InteractionLimits {
  ViewLimits view{};
  LinkLimits link{};
  CollaboratorLimits collaborator{};
  ReaderLimits reader{};
  HostLimits host{};
  AgentRunLimits agent{};
  bool operator==(const InteractionLimits &) const = default;
};

/// The process-wide holder of the limits in force.
[[nodiscard]] inline LiveLimits<InteractionLimits> &liveInteractionLimits() {
  static LiveLimits<InteractionLimits> live;
  return live;
}
/// The limits in force now; read where a bound is checked.
[[nodiscard]] inline const InteractionLimits &interactionLimits() noexcept {
  return liveInteractionLimits().get();
}
/// Replaces the limits in force. Thread-safe.
inline void setInteractionLimits(InteractionLimits limits) {
  liveInteractionLimits().publish(std::move(limits));
}

/// Puts @p limits in force and restores what was in force when it goes.
class ScopedInteractionLimits {
public:
  explicit ScopedInteractionLimits(InteractionLimits limits)
      : scope_(liveInteractionLimits(), std::move(limits)) {}

private:
  ScopedLiveLimits<InteractionLimits> scope_;
};

} // namespace xanadu

#endif // COMMON_XANADU_INTERACTION_LIMITS_HPP
