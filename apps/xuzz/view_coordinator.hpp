/**
 * @file view_coordinator.hpp
 * @brief Dynamic presentation coordinator for Unified, Xanadoc, and Zigzag view
 * modes.
 */
#ifndef XUZZ_VIEW_COORDINATOR_HPP
#define XUZZ_VIEW_COORDINATOR_HPP

#include <memory>
#include <utility>

#include <gleditor/renderer.hpp>
#include <gleditor/state.hpp>

#include "cli.hpp"
#include "common/ui/slice/zigzag_visualizer.hpp"
#include "common/ui/xanadoc/bridge_coordinator.hpp"
#include "common/ui/xanadoc/views.hpp"

namespace xuzz {

class ViewCoordinator {
public:
  ViewCoordinator(xanadu::Views &views,
                  std::shared_ptr<zigzag::ZigzagVisualizer> visualizer,
                  xanadu::BridgeCoordinator &bridgeCoordinator,
                  xanadu::SatelloidOverlay &satelloids, RendererRef renderer,
                  AppStateRef state);

  /// @param chosen Whether a person asked for this mode (a key, a command, or
  ///        --view). Only the program's own defaults pass false.
  void setViewMode(ViewMode mode, bool chosen = true);
  [[nodiscard]] ViewMode viewMode() const noexcept { return mode_; }

  /// A system store is a slice and nothing else: show it alone, so no blank
  /// page shows behind it -- unless a person has picked a view, which stays.
  void openSliceOnly();
  [[nodiscard]] bool viewModeChosen() const noexcept { return chosen_; }

  void cycleViewMode();
  ViewCoordinator *
  setModeChangedHandler(std::function<void(ViewMode)> handler) {
    modeChanged_ = std::move(handler);
    return this;
  }
  void apply();

private:
  xanadu::Views &views_;
  std::shared_ptr<zigzag::ZigzagVisualizer> visualizer_;
  xanadu::BridgeCoordinator &bridgeCoordinator_;
  xanadu::SatelloidOverlay &satelloids_;
  RendererRef renderer_;
  AppStateRef state_;
  ViewMode mode_{ViewMode::Unified};
  bool chosen_{false};
  std::function<void(ViewMode)> modeChanged_;
};

} // namespace xuzz

#endif // XUZZ_VIEW_COORDINATOR_HPP
