/**
 * @file settings_outline.hpp
 * @brief The settings store as a readable outline: each group with a heading
 *        that says what it holds and how many settings and subgroups it has,
 *        its member settings with their notes, and its subgroups
 *        (design/projects/limits-as-settings.md approval 9).
 *
 * Device-free. Built from a `SystemStoreModel`, so what the outline lists is
 * what the store holds: a group a user adds, or a row a later build seeds,
 * appears with no list to keep. Only the one-line purpose of each top-level
 * group is written here, and a test checks that every top-level group of the
 * registry has one.
 */
#ifndef COMMON_XANADU_SETTINGS_OUTLINE_HPP
#define COMMON_XANADU_SETTINGS_OUTLINE_HPP

#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/system_docs.hpp"

namespace xanadu {

/// What a top-level group of `system://settings` is for, in a sentence.
struct GroupPurpose {
  std::string_view group;
  std::string_view purpose;
};

inline constexpr std::array kGroupPurposes{
    GroupPurpose{"vortex", "the Vortex VM, its frames, logic engine, "
                           "stdlib and module ABI"},
    GroupPurpose{"vql", "the VQL query language run ceilings"},
    GroupPurpose{"vpl", "the VPL array language cycle budget"},
    GroupPurpose{"vlace", "the vlace functional language bounds"},
    GroupPurpose{"vprolog", "the Prolog front end bounds"},
    GroupPurpose{"vicon", "the vicon goal-directed language bounds"},
    GroupPurpose{"config", "JSON config documents read as lenses"},
    GroupPurpose{"vagent", "the vagent agent language policy limits"},
    GroupPurpose{"mesh", "the mesh network of Vortex programs"},
    GroupPurpose{"arena", "the ZigZag arena, its readers and decoders"},
    GroupPurpose{"lens", "lens adapters over foreign data"},
    GroupPurpose{"quotation", "quotation resolution, previews and overlays"},
    GroupPurpose{"evidence", "the evidence adapters: capture, effects, mail, "
                             "IRC and composition"},
    GroupPurpose{"store", "stores, session containers and caches on disk"},
    GroupPurpose{"publication", "publication download, discovery, "
                                "subscriptions and link exchange"},
    GroupPurpose{"swarm", "the BitTorrent swarm: connections, rendezvous, "
                          "waits and bencode"},
    GroupPurpose{"identity", "identity proof of work and the actor queue"},
    GroupPurpose{"view", "transductive view walks"},
    GroupPurpose{"link", "the link browser: overlays, packages, margins"},
    GroupPurpose{"ui", "user interface bounds, such as collaborators"},
};

/// The purpose of top-level group @p group, or empty when none is written.
[[nodiscard]] constexpr std::string_view
purposeOfGroup(const std::string_view group) noexcept {
  for (const auto &entry : kGroupPurposes)
    if (entry.group == group) return entry.purpose;
  return {};
}

/// One group of the outline.
struct SettingsOutlineGroup {
  /// Dotted path, `vortex.frame`.
  std::string path;
  /// What a person hears for the group: its path, purpose, and counts.
  std::string heading;
  /// The settings directly in the group.
  std::vector<const SettingEntry *> settings;
  std::vector<SettingsOutlineGroup> children;
};

namespace detail {

[[nodiscard]] inline std::size_t
settingsUnder(const SettingsOutlineGroup &group) noexcept {
  std::size_t count = group.settings.size();
  for (const auto &child : group.children) count += settingsUnder(child);
  return count;
}

inline SettingsOutlineGroup outlineOf(const SystemStoreModel &model,
                                      const SettingGroup &group,
                                      std::vector<std::string> parts) {
  parts.push_back(group.name);
  const bool topLevel = parts.size() == 1;
  SettingsOutlineGroup outline;
  for (const auto &part : parts)
    outline.path += (outline.path.empty() ? "" : ".") + part;
  for (const auto &leaf : group.memberSettingNames) {
    if (const auto entry = model.findIn(parts, leaf))
      outline.settings.push_back(&*entry);
  }
  for (const auto &child : group.childSubgroups)
    outline.children.push_back(outlineOf(model, child, parts));
  const auto total = settingsUnder(outline);
  outline.heading  = std::format("Group {}: {} setting{}", outline.path, total,
                                total == 1 ? "" : "s");
  if (!outline.children.empty())
    outline.heading += std::format(", {} subgroup{}", outline.children.size(),
                                   outline.children.size() == 1 ? "" : "s");
  if (topLevel) {
    if (const auto purpose = purposeOfGroup(group.name); !purpose.empty())
      outline.heading += std::format(". {}", purpose);
  }
  return outline;
}

} // namespace detail

/// The groups of @p model as an outline; the entries point into @p model.
[[nodiscard]] inline std::vector<SettingsOutlineGroup>
settingsOutline(const SystemStoreModel &model) {
  std::vector<SettingsOutlineGroup> result;
  for (const auto &group : model.groups()) {
    if (group.name.empty() && group.memberSettingNames.empty() &&
        group.childSubgroups.empty())
      continue;
    result.push_back(detail::outlineOf(model, group, {}));
  }
  return result;
}

} // namespace xanadu

#endif // COMMON_XANADU_SETTINGS_OUTLINE_HPP
