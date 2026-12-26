#pragma once

// Role marks on program-image and executor cells, as dimensions and not as
// text. A mark used to be a text cell ("var.slot", "predicate", a verb
// spelling) that readers compared by `textOf`; a text enum is a grammar the
// store cannot see. Here a role is the dimension a cell leaves along, so a
// reader asks "does this cell sit on d.var-slot" and the spelling lives in
// exactly one table. The target of a mark link is a fresh empty cell: a shared
// target would collide on the single inbound slot a dimension gives a cell.

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace xanadu::vagent {

/// What a host-step cell (a `+d.step` member of a clause spine) performs.
enum class HostVerb : std::uint8_t {
  Believe,
  Forget,
  Revise,
  Adopt,
  Install,
  Uninstall,
  Mount,
  Unmount,
  Emit,
  Await,
  Achieve,
  Tell,
  Untell,
  Stop,
  Ask,
  Drop,
  Spawn,
  Consume,
  EffectCall,
  CapCall,
  /// A §5.2 spine step calling a `std:meta` verb; the step's `verb`
  /// record names which one.
  Meta,
  /// A §5.2 spine step calling a spine-bodied member method.
  MemberCall,
};

inline constexpr std::size_t kHostVerbCount =
    static_cast<std::size_t>(HostVerb::MemberCall) + 1;

/// The dimension names, in `HostVerb` order: the one place a verb is spelled
/// as a role.
inline constexpr std::array<std::string_view, kHostVerbCount>
    kHostVerbDimNames = {
        "d.host-believe",    "d.host-forget",  "d.host-revise",
        "d.host-adopt",      "d.host-install", "d.host-uninstall",
        "d.host-mount",      "d.host-unmount", "d.host-emit",
        "d.host-await",      "d.host-achieve", "d.host-tell",
        "d.host-untell",     "d.host-stop",    "d.host-ask",
        "d.host-drop",       "d.host-spawn",   "d.host-consume",
        "d.host-effectcall", "d.host-capcall", "d.host-meta",
        "d.host-membercall",
};

/// The other role dimensions this file owns, appended to the agent filing set
/// so a session never mints them under a live mark.
inline constexpr std::string_view kVarSlotDimName    = "d.var-slot";
inline constexpr std::string_view kPredicateDimName  = "d.predicate-symbol";
inline constexpr std::string_view kParentPeerDimName = "d.parent-peer";

/// A verb's spelling where a wire or display string is required (outbox
/// `kind`, the `__kind` wire field). Output only: nothing parses it back.
[[nodiscard]] constexpr std::string_view hostVerbName(HostVerb verb) noexcept {
  return kHostVerbDimNames[static_cast<std::size_t>(verb)].substr(
      std::string_view{"d.host-"}.size());
}

/// The resolved role dimensions. Resolve once before any mark is taken: a
/// dimension minted under a live mark rolls back with it.
struct StepMarks {
  std::array<DimRef, kHostVerbCount> verbs{};
  DimRef varSlot{noCell};
  DimRef predicate{noCell};
  DimRef parentPeer{noCell};

  [[nodiscard]] static StepMarks resolve(VortexCore &core) {
    StepMarks marks;
    for (std::size_t i = 0; i < kHostVerbCount; ++i)
      marks.verbs[i] = core.findOrMintDimension(kHostVerbDimNames[i]);
    marks.varSlot    = core.findOrMintDimension(kVarSlotDimName);
    marks.predicate  = core.findOrMintDimension(kPredicateDimName);
    marks.parentPeer = core.findOrMintDimension(kParentPeerDimName);
    return marks;
  }

  /// Which verb @p step performs, absent when it is a fragment member.
  [[nodiscard]] std::optional<HostVerb>
  verbOf(const zigzag::ArenaManifold &arena, CellRef step) const {
    for (std::size_t i = 0; i < kHostVerbCount; ++i)
      if (arena.linked(step, verbs[i], Posward))
        return static_cast<HostVerb>(i);
    return std::nullopt;
  }

  const StepMarks &markVerb(zigzag::ArenaManifold &arena, CellRef step,
                            HostVerb verb) const {
    mark(arena, step, verbs[static_cast<std::size_t>(verb)]);
    return *this;
  }
  const StepMarks &markVarSlot(zigzag::ArenaManifold &arena,
                               CellRef holder) const {
    mark(arena, holder, varSlot);
    return *this;
  }
  const StepMarks &markPredicate(zigzag::ArenaManifold &arena,
                                 CellRef symbol) const {
    mark(arena, symbol, predicate);
    return *this;
  }
  const StepMarks &markParentPeer(zigzag::ArenaManifold &arena,
                                  CellRef peerName) const {
    mark(arena, peerName, parentPeer);
    return *this;
  }

  [[nodiscard]] static bool has(const zigzag::ArenaManifold &arena,
                                CellRef cell, DimRef dim) {
    return arena.linked(cell, dim, Posward).has_value();
  }

private:
  static void mark(zigzag::ArenaManifold &arena, CellRef cell, DimRef dim) {
    zigzag::expectWritten(arena.link(cell, dim, Posward, arena.makeCell()));
  }
};

} // namespace xanadu::vagent
