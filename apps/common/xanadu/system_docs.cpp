/**
 * @file system_docs.cpp
 * @brief Sovereign system xanadocs managing runtime parameters.
 */
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/limits.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/config.hpp"
#include "common/xanadu/format.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/runtime/epistemic_limits.hpp"
#include "common/xanadu/version.hpp"
#include <gleditor/logging.hpp>
#include <gleditor/ranges.hpp>

#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dimension_registry.hpp"
#include "common/xanadu/zigzag/manifold.hpp"
#include <gleditor/color.hpp>

namespace xanadu {

std::string settings::uiFontFamilyKey(gleditor::ui::FontRole role) {
  return "ui.font." +
         std::string(
             gleditor::ui::kFontRoleNames.at(static_cast<std::size_t>(role))) +
         ".family";
}
std::string settings::uiFontPointsKey(gleditor::ui::FontRole role) {
  return "ui.font." +
         std::string(
             gleditor::ui::kFontRoleNames.at(static_cast<std::size_t>(role))) +
         ".points";
}

std::string defaultSystemDocSchema(const SystemDocKind kind) {
  switch (kind) {
  case SystemDocKind::Keymap:
    return "Schema and Purpose\n\n"
           "Purpose:\n"
           "The sovereign Keymap system xanadoc manages interactive keyboard "
           "shortcuts and hotkey bindings across Xuzz sessions. Each entry "
           "maps an application action identifier to a key combination "
           "string.\n\n"
           "Schema:\n"
           "A binding is a setting named for its action, whose value is the "
           "key combination. An action that takes arguments (view takes the "
           "three axis names) keeps them as one cell each along d.args from "
           "the setting; no argument is ever written into the name. User "
           "macros are the members of the macro group, whose value is the "
           "macro's query; they are bound by a setting of the macro's name. "
           "input.modalGlobalCommands holds one allowed command per d.args "
           "cell; an empty rank disables global commands in modal scopes.\n"
           "new-doc: Action shortcut to create a new sovereign document. "
           "Default is Ctrl+N.\n"
           "open-doc: Action shortcut to open an existing xanadoc from "
           "storage. Default is Ctrl+O.\n"
           "close-doc: Action shortcut to close the active document. Default "
           "is Ctrl+W.\n"
           "forward: Action shortcut to advance document head. Default is "
           "Ctrl+Shift+N.\n"
           "scrub-forward: Action shortcut to scrub forward along hypertime "
           "branch. Default is Ctrl+].\n"
           "scrub-backward: Action shortcut to scrub backward along hypertime "
           "branch. Default is Ctrl+[.\n"
           "hypertime-map: Action shortcut to toggle visual hypertime tree "
           "display. Default is Ctrl+H.\n"
           "radial-menu: Action shortcut to open context-sensitive radial "
           "menu. Default is Ctrl+M.\n"
           "Selected-link navigation, all on Alt+Shift: link next and "
           "previous N and P; member next and previous J and K; place next "
           "and previous L and H; cross X; enter Return; return to origin O; "
           "docked controls/read I; dismiss D; activity back B, which steps "
           "back through visits "
           "rather than document versions. overview-toggle: show or hide the "
           "overview of every open page, Alt+Shift+V.\n";
  case SystemDocKind::Settings:
    return "Schema and Purpose\n\n"
           "Purpose:\n"
           "The sovereign Settings system xanadoc controls global text layout "
           "metrics, typography parameters, visual themes, and automatic "
           "persistence intervals.\n\n"
           "Schema:\n"
           "fontSize: Base font size in device-independent points (pt). "
           "Default is 16.\n"
           "fontFamily: Font family name resolved via Fontconfig. Default is "
           "Monospace.\n"
           "lineHeight: Proportional line spacing multiplier relative to font "
           "height. Default is 1.4.\n"
           "autoSaveSeconds: Inactivity interval in seconds before changes are "
           "committed. Default is 5.\n"
           "theme: Color scheme palette identifier (system, light, dark). "
           "Default is system.\n"
           "vagent.max_actors: Agents per runtime. Default is 128.\n"
           "vagent.max_mailbox: Queued messages per agent. Default is 128.\n"
           "vagent.max_deliveries: Outstanding sends per runtime. Default is "
           "4096.\n"
           "vagent.value_operations: Operations in one value checkpoint. "
           "Default is 65536.\n"
           "vagent.belief_event_depth: Settle rounds per turn. Default is 16.\n"
           "vagent.condition_fuel: VM steps per where or await-guard "
           "condition. Default is 1000.\n"
           "vagent.maintain_backoff: Seconds before a maintain intention is "
           "re-adopted after its restorer failed or was dropped. Default is "
           "30.\n"
           "vagent.maintain_backoff_ms: Milliseconds before a maintain "
           "intention is re-adopted. Default is 30000.\n"
           "vagent.send_retries: Redeliveries before an unanswered send is "
           "abandoned. Default is 5.\n"
           "vagent.send_retry_interval: Seconds between redeliveries. Default "
           "is 1.\n"
           "vagent.send_retry_interval_ms: Milliseconds between redeliveries. "
           "Default is 1000.\n"
           "vagent.renew_fraction: Fraction of a lease elapsed before renewal "
           "starts, in (0, 1). Default is 0.8.\n"
           "vagent.ready_per_message: Wake turns run between two message "
           "turns. Default is 4.\n"
           "vagent.compact_every: Turns between arena compactions. Default is "
           "64.\n"
           "vagent.max_instructions: Per-turn instruction budget granted to "
           "each agent. Default is 10000000.\n"
           "vagent.spawn_stamp: Fixed hashcash stamp for host-issued spawns. "
           "Default is vagent-local-spawn.\n"
           "vagent.max_sources: Epistemic source admission bound; positive. "
           "Default is 128.\n"
           "vagent.max_candidates: Epistemic query admission bound; positive. "
           "Default is 1024.\n";
  case SystemDocKind::Layout:
    return "Schema and Purpose\n\n"
           "Purpose:\n"
           "The sovereign Layout system xanadoc defines multi-column page "
           "dimensions, notification toast anchors, pouch dock orientation, "
           "and optic ribbon rendering flags.\n\n"
           "Schema:\n"
           "columns: Number of parallel document columns displayed "
           "simultaneously. Default is 2.\n"
           "pageWidthPx: Logical page rendering width in pixels. Default is "
           "800.\n"
           "pageHeightPx: Logical page rendering height in pixels. Default is "
           "1000.\n"
           "toastAnchor: Notification anchor position (top-right, top-left, "
           "bottom-right, bottom-left, top-center). Default is top-right.\n"
           "toastOffsetX: Horizontal offset in pixels for toast notification "
           "window. Default is 24.\n"
           "toastOffsetY: Vertical offset in pixels for toast notification "
           "window. Default is 48.\n"
           "pouchDock: Edge alignment for span drop pouches (left or right). "
           "Default is right.\n"
           "documentSpacingX: Horizontal gap between parallel document columns "
           "in pixels. Default is 70.\n"
           "readableTextPx: On-screen height, in screen pixels, of a line of "
           "document text at the default zoom and wherever the camera frames "
           "a passage for reading, including bringing a linked document "
           "alongside; the overview panel shows the whole scene instead. Zero "
           "frames whole pages. Default is 16.\n"
           "transclusionPrisms: Enable Identity Gold volumetric prisms for "
           "transcluded spans. Default is true.\n"
           "transclusionLoom: Bundle adjacent rank transclusions into "
           "continuous "
           "golden looms. Default is true.\n"
           "xanalinkRibbons: Enable cyan and magenta 3D optical link ribbons. "
           "Default is true.\n"
           "physics:\n"
           "  kRepel: Soft-body Coulomb repulsion constant between documents. "
           "Default is 4500.0.\n"
           "  kPlane: Spring constant pulling active documents to Z = 0 "
           "reading plane. Default is 14.0.\n"
           "  kAlign: Collinear link alignment spring constant. Default is "
           "28.0.\n"
           "  kTier: Depth holding spring constant for background corpora. "
           "Default is 12.0.\n"
           "  kDamping: Linear velocity damping coefficient. Default is 7.5.\n"
           "  backgroundDepthZ: Resting background depth coordinate. Default "
           "is -40.0.\n"
           "  defaultGap: Minimum comfortable horizontal reading gap. Default "
           "is 8.0.\n"
           "  maxForce: Maximum instantaneous physical force magnitude. "
           "Default is 10000.0.\n"
           "  maxVelocity: Maximum linear velocity magnitude for physical "
           "stability. Default is 1000.0.\n"
           "  timeStep: Default simulation time step in seconds. Default is "
           "0.016.\n"
           "beams:\n"
           "  bandStrandLimit: Maximum number of ribbon strands per link band. "
           "Default is 7.\n"
           "  bandStrandPitch: Spacing between strands in beam widths. Default "
           "is 2.2.\n"
           "  bandFillAlpha: Alpha multiplier for inner band fill strands. "
           "Default is 0.85.\n"
           "  stubWidthOfBeam: Width multiplier for margin anchor spine "
           "relative to beam width. Default is 1.35.\n"
           "  stubMinOfLine: Shortest margin anchor bracket as fraction of "
           "line height. Default is 0.9.\n"
           "  marginKerf: Gap between margin anchors sharing a lane. Default "
           "is 0.04.\n"
           "  bypassDepthPerDoc: Z offset per document passed when routing "
           "behind. Default is -20.0.\n"
           "  bypassDepthLimit: Deepest Z offset for bypass routing. Default "
           "is -120.0.\n"
           "  curveSegments: Curve subdivision segment count for NURBS "
           "routing. Default is 32, bounded 8 to 256.\n"
           "  curveHandleShare: Endpoint tangent reach as a share of the gap. "
           "Default 0.3.\n"
           "  inactiveLinkAlpha: Other links recede while one is selected. "
           "Default 0.35.\n"
           "  curveWeight: Rational weight of the inner controls. Default "
           "1.0.\n"
           "  gatheringShare: Endset hubs gather at this fraction of the gap. "
           "Default 0.32.\n"
           "  loomBundlingEnabled: Group contiguous rank transclusion strands "
           "into unified laminar looms. Default is true.\n"
           "  loomAlpha: Semi-transparent resting alpha for golden "
           "transclusion "
           "looms. Default is 0.35.\n"
           "  loomHoverAlpha: Active or hovered alpha for brightened "
           "transclusion "
           "strands. Default is 1.0.\n"
           "  zFightJitterAmplitude: Deterministic small Z nudge (+/-), "
           "derived from each beam's own link or tag id, so beams that "
           "cross in screen space rarely land at exactly the same depth. "
           "Default is 0.6.\n"
           "  activeZBoost: Z boost added to the active or selected link's "
           "beam, kept well clear of zFightJitterAmplitude so the selected "
           "beam always renders in front of a crossing one. Default is "
           "4.0.\n"
           "zigzag: System-slice presentation policy for cell card padding, "
           "content width limits, rank clearance, HUD spacing, and "
           "connection beam width. All lengths are logical pixels.\n"
           "zigzag.minReadableTextPx: Smallest on-screen height, in screen "
           "pixels, of a line of card text when the presentation sits beside "
           "a page; below it the presentation is scaled up, never down. Zero "
           "keeps the page's own scale. Default is 14.\n";
  case SystemDocKind::UI:
    return "Schema and Purpose\n\n"
           "Purpose:\n"
           "The sovereign UI system xanadoc configures visibility of chrome "
           "bars, status indicators, hypertime navigation overlays, and "
           "interactive radial action wheels.\n\n"
           "Schema:\n"
           "notificationPosition: Screen location for system notifications. "
           "Default is top-right.\n"
           "notificationDurationMs: Duration in milliseconds before "
           "notifications dismiss. Default is 3000.\n"
           "tabBarVisible: Flag indicating whether top document tab bar is "
           "visible. Default is true.\n"
           "statusBarVisible: Flag indicating whether bottom status bar is "
           "visible. Default is true.\n"
           "hypertimeMapVisible: Flag indicating whether hypertime graph "
           "overlay is open. Default is false.\n"
           "ui.scale and ui.fontScale: Positive finite geometry and typography "
           "multipliers; both default to 1. ui.safeMarginShare: Safe-area "
           "margin fraction, 0 to 0.5, default 0.05. ui.minFontPx and "
           "ui.minTouchPx: Positive finite minimum font and touch sizes in "
           "pixels, defaults 9 and 44.\n"
           "ui.font.caption, ui.font.label, ui.font.body, ui.font.title and "
           "ui.font.mono: Each role has family and points settings. Defaults "
           "are Sans 10, Sans 12, Sans 12, Sans Bold 18 and Monospace 12. "
           "Family must be nonempty; point size must be positive and finite. "
           "Document fonts remain in system://settings.\n"
           "Input and text presentation: FocusManager owns scope registration, "
           "activation order and modal isolation. Each modal blocks background "
           "input and permits only configured global commands. Labels use "
           "typed typography roles and TextFit boxes; full accessible names "
           "remain available when visual labels are ellipsized or hidden.\n"
           "radialMenu: Nested configuration dictionary defining action items, "
           "icons, and radial radius.\n"
           "overview.visible, overview.widthPx, overview.heightPx, "
           "overview.leftPx, overview.bottomPx: Whether the overview panel "
           "is shown -- every open page condensed into the lower left, with "
           "the camera's view outlined -- its size, and its distance from the "
           "window's left and bottom edges, in logical pixels. Defaults are "
           "true, 220, 160, 16 and 56.\n"
           "overview.backgroundColour, overview.pageColour, "
           "overview.viewportColour, overview.markColour: Its colours as RGBA "
           "integers; marks show the selected link's chosen places and the "
           "focused ZigZag card.\n"
           "tether: A temporary quotation tendril. rootWidthPx and tipWidthPx "
           "default to 4.5 and 1 logical pixels. sagPx and sagShare bound "
           "the curve (40 and 0.18). pointerRadiusPx and pointerGapPx keep "
           "the target clear (6 and 2). texturePeriodPx and textureStrength "
           "control stationary fibres (24 and 0.25). colour is packed RGBA "
           "(0xDDB441DC). reducedMotion follows input directly and cancels "
           "without a spring transition (false).\n"
           "satelloidCard, tetherCard and hullCard: Preferred widthPx and "
           "heightPx in logical pixels, defaults 200 by 180, 190 by 88 and "
           "260 by 46. Positive finite lengths grow for typography within "
           "maxWidthShare and maxHeightShare (0.1 to 1, default 0.9). "
           "maxLines bounds preview lines (1 to 10, default 3). World labels "
           "hide below the typography minimum projected font size; full "
           "names and card selection remain available.\n"
           "quotationModal, telescopeModal and hypertimeModal: Preferred "
           "widthPx and heightPx in logical pixels, defaults 840 by 560, "
           "860 by 560 and 640 by 460. Positive finite values are required. "
           "Their maxWidthShare and maxHeightShare bound the modal to "
           "safe-area shares, range 0.1 to 1, default 0.95.\n"
           "pouchPanel.widthPx and storePanel.widthPx: Preferred panel widths "
           "in logical pixels, defaults 320 and 340. Positive finite values "
           "are required. The panels grow for readable controls within their "
           "safe-area limits.\n"
           "pouchPanel.maxWidthShare, pouchPanel.maxHeightShare, "
           "storePanel.maxWidthShare and storePanel.maxHeightShare: Maximum "
           "shares of safe width and height, range 0.1 to 1. Width defaults "
           "are 0.9 and height defaults are 1.\n"
           "linkPanel.font: Caption, label, body, title or mono role name "
           "(lowercase); default is label. Empty also follows label. Legacy "
           "explicit font descriptions remain accepted and follow "
           "display and font scales.\n"
           "linkPanel.maxLines: Maximum wrapped description lines; default 3, "
           "range 1 to 20. linkPanel.maxWidthShare and "
           "linkPanel.maxHeightShare: "
           "Maximum shares of the safe area; width default 0.9, height default "
           "1, "
           "range 0.1 to 1.\n"
           "linkPanel.marginPx, linkPanel.topPx, linkPanel.paddingPx, "
           "linkPanel.lineGapPx: The panel's distance from the window's right "
           "and top edges, its inner space and its line spacing, in logical "
           "pixels. Defaults are 16, 44, 10 and 4.\n"
           "linkPanel.backgroundColour, linkPanel.textColour, "
           "linkPanel.mutedColour, linkPanel.buttonColour: Panel colours as "
           "RGBA integers, the muted one for unset choices, members not in "
           "view and buttons that would be refused.\n"
           "linkPanel.chosenEdgeWidthPx, linkPanel.memberEdgeWidthPx: "
           "Same-hue edge widths for the active chosen occurrence and "
           "secondary occurrences, in device pixels. Defaults are 2.5 and 1.\n";
  case SystemDocKind::Pouches:
    return "Schema and Purpose\n\n"
           "Purpose:\n"
           "The sovereign Pouches system xanadoc specifies persistent staging "
           "zones for ghost spanables, link targets, and scratchpad passages "
           "awaiting hyperlinking.\n\n"
           "Schema:\n"
           "zone: List of named staging pouches available in the UI for "
           "dragging and collecting spans. Default zones are To Link, Notes "
           "for Later, and Scratch.\n";
  case SystemDocKind::Count:
    return "";
  }
  return "";
}

std::string defaultSystemDocNotes(const SystemDocKind kind) {
  switch (kind) {
  case SystemDocKind::Keymap:
    return "Notes\n\n"
           "User Annotations and Customization Record:\n"
           "This page is reserved for author notes, keybinding rationale, and "
           "custom shortcut modifications.\n";
  case SystemDocKind::Settings:
    return "Notes\n\n"
           "User Annotations and Customization Record:\n"
           "This page is reserved for author notes, typographic preferences, "
           "and display calibration details.\n";
  case SystemDocKind::Layout:
    return "Notes\n\n"
           "User Annotations and Customization Record:\n"
           "This page is reserved for author notes, screen dimension notes, "
           "and optical rendering customizations.\n";
  case SystemDocKind::UI:
    return "Notes\n\n"
           "User Annotations and Customization Record:\n"
           "Edit ui.scale or ui.fontScale to resize chrome independently of "
           "documents. Set ui.font.<role>.family and ui.font.<role>.points "
           "to customize caption, label, body, title or mono. Each setting's "
           "native d.schemas and d.notes ranks describe its value and "
           "defaults. "
           "Choose a role in linkPanel.font to keep that panel following live "
           "typography; existing explicit font descriptions still work.\n\n"
           "Labels grow with UI and font scales. Increase pouchPanel.widthPx "
           "or "
           "drag the pouch drawer edge to give labels more room. World cards "
           "retain full accessible names when their projected labels hide. "
           "Tab follows layout order inside the active scope; Escape closes "
           "it. Modal global commands remain subject to the keymap allow "
           "list.\n\n"
           "This page is reserved for author notes, workflow preferences, and "
           "custom radial action mappings.\n";
  case SystemDocKind::Pouches:
    return "Notes\n\n"
           "User Annotations and Customization Record:\n"
           "This page is reserved for author notes, research taxonomy, and "
           "span drop zone organization notes.\n";
  case SystemDocKind::Count:
    return "";
  }
  return "";
}

std::filesystem::path systemDocDirectory(const SystemDocKind kind) {
  return std::filesystem::path(configPath()).parent_path() / "system" /
         systemDocName(kind);
}

namespace {

MicroversionId
resolveStartingVersion(const Store &store,
                       const std::optional<MicroversionId> &parent) {
  if (parent) {
    return *parent;
  }
  if (store.currentVersions().empty()) {
    return MicroversionId{};
  }
  return store.currentVersions().front();
}

std::vector<std::string> splitTokens(const std::string_view str,
                                     const char delim) {
  std::vector<std::string> tokens;
  std::size_t start = 0;
  while (start < str.size()) {
    auto end = str.find(delim, start);
    if (end == std::string_view::npos) {
      end = str.size();
    }
    tokens.emplace_back(str.substr(start, end - start));
    start = end + 1;
  }
  return tokens;
}

zigzag::DimRef getOrMakeDim(Store &store, MicroversionId &cur,
                            zigzag::Manifold &manifold,
                            const std::string_view name) {
  // Only ever called with the kDim* constants, which are not empty, so the
  // one refusal a store-backed getOrCreate() has cannot happen here.
  return zigzag::DimensionRegistry::instance()
      .getOrCreate(store, cur, manifold, name)
      .value();
}

/// The cell among @p cells whose text reads @p name.
template <std::ranges::input_range Cells>
std::optional<zigzag::CellRef>
cellNamed(Cells &&cells, const zigzag::Manifold &manifold,
          const std::string_view name, const SpanReader &reader) {
  return zigzag::firstOf(std::forward<Cells>(cells) |
                         std::views::filter([&](const zigzag::CellRef cell) {
                           return manifold.textOf(cell, reader) == name;
                         }));
}

std::optional<zigzag::CellRef>
findPrototypeCell(const zigzag::Manifold &manifold,
                  const zigzag::DimRef schemasDim,
                  const std::string_view typeName, const SpanReader &reader) {
  const auto norm = [](const std::string_view t) -> std::string_view {
    if (t == "double") return "float";
    if (t == "int" || t == "int64") return "integer";
    if (t == "boolean") return "bool";
    return t;
  };
  const auto targetNorm = norm(typeName);
  return zigzag::firstOf(zigzag::rankAfter(manifold, schemasDim, schemasDim) |
                         std::views::filter([&](const zigzag::CellRef cell) {
                           const auto cellType = manifold.textOf(cell, reader);
                           return cellType == typeName ||
                                  norm(cellType) == targetNorm;
                         }));
}

MicroversionId makeValueCell(Store &store, MicroversionId cur,
                             const CellValue &val, zigzag::CellRef &outRef) {
  if (std::holds_alternative<double>(val)) {
    cur = store.makeScalarCell(cur, std::get<double>(val));
  } else if (std::holds_alternative<std::int64_t>(val)) {
    cur = store.makeScalarCell(cur, std::get<std::int64_t>(val));
  } else if (std::holds_alternative<bool>(val)) {
    cur = store.makeScalarCell(cur, std::get<bool>(val));
  } else {
    cur = store.makeCell(cur, std::get<std::string>(val));
  }
  outRef = store.cellRefOf(cur).value();
  return cur;
}

/// The integer @p val reads as under the "integer" type: a stored integer, a
/// whole double, or text that parses as one. Nothing for any other value.
std::optional<std::int64_t> integerOf(const CellValue &val) {
  if (const auto *const n = std::get_if<std::int64_t>(&val)) return *n;
  if (const auto *const d = std::get_if<double>(&val)) {
    constexpr auto lowest =
        static_cast<double>(std::numeric_limits<std::int64_t>::min());
    // -lowest is 2^63, the first double above every int64.
    if (std::floor(*d) != *d || !(*d >= lowest && *d < -lowest)) {
      return std::nullopt;
    }
    return static_cast<std::int64_t>(*d);
  }
  if (const auto *const text = std::get_if<std::string>(&val)) {
    try {
      return std::stoll(*text);
    } catch (...) {
      return std::nullopt;
    }
  }
  return std::nullopt;
}

/// Why @p value is outside @p bounds, or nothing when it is inside.
std::optional<std::string> rangeRefusal(const IntegerBounds &bounds,
                                        const std::int64_t value) {
  if (bounds.min && value < *bounds.min) {
    return std::format("(value {}) is below the minimum {}", value,
                       *bounds.min);
  }
  if (bounds.max && value > *bounds.max) {
    return std::format("(value {}) is above the maximum {}", value,
                       *bounds.max);
  }
  return std::nullopt;
}

bool matchShape(const SettingSchemaShape &shape,
                const std::span<const CellValue> values,
                std::string *const errOut, const bool enforceRange) {
  if (values.size() != shape.expectedTypes.size()) {
    if (errOut != nullptr) {
      *errOut = "Element count mismatch: expected " +
                std::to_string(shape.expectedTypes.size()) + ", got " +
                std::to_string(values.size());
    }
    return false;
  }
  for (std::size_t i = 0; i < values.size(); ++i) {
    const auto &expected = shape.expectedTypes[i];
    const auto &val      = values[i];
    if (expected == "float" || expected == "double") {
      if (!std::holds_alternative<double>(val) &&
          !std::holds_alternative<std::int64_t>(val)) {
        if (std::holds_alternative<std::string>(val)) {
          try {
            std::stod(std::get<std::string>(val));
          } catch (...) {
            if (errOut != nullptr) {
              *errOut = "Element " + std::to_string(i) + " is not a float";
            }
            return false;
          }
        } else {
          if (errOut != nullptr) {
            *errOut = "Element " + std::to_string(i) + " is not a float";
          }
          return false;
        }
      }
    } else if (expected == "integer" || expected == "int" ||
               expected == "int64") {
      if (!std::holds_alternative<std::int64_t>(val)) {
        if (std::holds_alternative<double>(val)) {
          const double d = std::get<double>(val);
          if (std::floor(d) != d) {
            if (errOut != nullptr) {
              *errOut = "Element " + std::to_string(i) + " is not an integer";
            }
            return false;
          }
        } else if (std::holds_alternative<std::string>(val)) {
          try {
            std::stoll(std::get<std::string>(val));
          } catch (...) {
            if (errOut != nullptr) {
              *errOut = "Element " + std::to_string(i) + " is not an integer";
            }
            return false;
          }
        } else {
          if (errOut != nullptr) {
            *errOut = "Element " + std::to_string(i) + " is not an integer";
          }
          return false;
        }
      }
      if (enforceRange && i < shape.bounds.size()) {
        // A value that is not an integer, or one a double cannot say exactly,
        // was refused above or is outside every int64 range.
        if (const auto value = integerOf(val)) {
          if (const auto why = rangeRefusal(shape.bounds[i], *value)) {
            if (errOut != nullptr) {
              *errOut = "Element " + std::to_string(i) + " " + *why;
            }
            return false;
          }
        }
      }
    } else if (expected == "bool" || expected == "boolean") {
      if (!std::holds_alternative<bool>(val)) {
        if (std::holds_alternative<std::string>(val)) {
          const auto &s = std::get<std::string>(val);
          if (s != "true" && s != "false" && s != "1" && s != "0") {
            if (errOut != nullptr) {
              *errOut = "Element " + std::to_string(i) + " is not a bool";
            }
            return false;
          }
        } else if (std::holds_alternative<std::int64_t>(val)) {
          const auto n = std::get<std::int64_t>(val);
          if (n != 0 && n != 1) {
            if (errOut != nullptr) {
              *errOut = "Element " + std::to_string(i) + " is not a bool";
            }
            return false;
          }
        } else {
          if (errOut != nullptr) {
            *errOut = "Element " + std::to_string(i) + " is not a bool";
          }
          return false;
        }
      }
    }
  }
  return true;
}

/// The first alternative of @p schema that @p values satisfies; the integer
/// bounds are checked only when @p enforceRange.
bool validateWith(const SettingSchema &schema,
                  const std::span<const CellValue> values,
                  std::string *const errOut, const bool enforceRange) {
  if (schema.alternatives.empty()) {
    return true;
  }
  std::string lastErr;
  for (const auto &alt : schema.alternatives) {
    if (matchShape(alt, values, &lastErr, enforceRange)) {
      return true;
    }
  }
  if (errOut != nullptr) {
    *errOut = "No schema alternative matched (" + lastErr + ")";
  }
  return false;
}

} // namespace

std::vector<SettingSpec> defaultSettingSpecs(const SystemDocKind kind) {
  std::vector<SettingSpec> specs;
  switch (kind) {
  case SystemDocKind::Layout:
    specs = {
        {.name    = std::string(settings::kColumns),
         .notes   = "Number of document columns in layout",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{2}}}}},
        {.name    = std::string(settings::kPageWidthPx),
         .notes   = "Width of each virtual page in pixels",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {800.0}}}},
        {.name    = std::string(settings::kReadableTextPx),
         .notes   = "On-screen height of a line of text at the default zoom",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{
                          LayoutConfig{}.readableTextPx}}}}},
        {.name    = std::string(settings::kPageHeightPx),
         .notes   = "Height of each virtual page in pixels",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1000.0}}}},
        {.name    = std::string(settings::kTransclusionPrisms),
         .notes   = "Render 3D prisms for transclusion bridges",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kTransclusionLoom),
         .notes   = "Enable loom view bundling for transclusions",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kXanalinkRibbons),
         .notes   = "Render curved ribbon links between xanadocs",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kPouchDock),
         .notes   = "Docking edge for pouch drawer ('left' or 'right')",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"right"}}}}},
        {.name    = std::string(settings::kPouchWidthPx),
         .notes   = "Width of pouch drawer in pixels",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {360.0}}}},
        {.name    = std::string(settings::kPhysicsKRepel),
         .notes   = "Repulsion spring stiffness",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {4500.0}}}},
        {.name    = std::string(settings::kPhysicsKPlane),
         .notes   = "In-plane alignment spring stiffness",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {14.0}}}},
        {.name    = std::string(settings::kPhysicsKAlign),
         .notes   = "Inter-page angle alignment stiffness",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {28.0}}}},
        {.name    = std::string(settings::kPhysicsKTier),
         .notes   = "Prominence tier spring stiffness",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {12.0}}}},
        {.name    = std::string(settings::kPhysicsKDamping),
         .notes   = "Velocity damping coefficient",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {7.5}}}},
        {.name    = std::string(settings::kPhysicsBackgroundDepthZ),
         .notes   = "Z-depth offset for background pages",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {-40.0}}}},
        {.name    = std::string(settings::kPhysicsDefaultGap),
         .notes   = "Default gap between pages in pixels",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {8.0}}}},
        {.name    = std::string(settings::kPhysicsSettleVelocityThreshold),
         .notes   = "Velocity cutoff for physics settle",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.02}}}},
        {.name    = std::string(settings::kPhysicsMaxForce),
         .notes   = "Maximum instantaneous physical force clamp",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {10000.0}}}},
        {.name    = std::string(settings::kPhysicsMaxVelocity),
         .notes   = "Maximum linear velocity clamp",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1000.0}}}},
        {.name    = std::string(settings::kPhysicsTimeStep),
         .notes   = "Physics simulation time delta in seconds",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.016}}}},
        {.name    = "beams.connectorWidthOfLine",
         .notes   = "Authored connector thickness relative to text line height",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.40}}}},
        {.name  = "beams.gutterMinimumWidthOfLine",
         .notes = "Minimum connector stroke allowed when fitting gutter lanes",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.30}}}},
        {.name  = "beams.anchorReachSeconds",
         .notes = "Selected occurrence terminal extension/retraction seconds; "
                  "zero cuts",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.25}}}},
        {.name    = "beams.anchorReducedMotion",
         .notes   = "Cut selected anchor terminals directly to their target",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {false}}}},
        {.name    = "beams.bracketInkShare",
         .notes   = "Authored bracket ink intensity on paper",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.60}}}},
        {.name    = "beams.bracketWidthOfLine",
         .notes   = "Exact margin bracket stroke relative to text line height",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.10}}}},
        {.name    = std::string(settings::kBeamsBandStrandLimit),
         .notes   = "Max strands in a ribbon band",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{7}}}}},
        {.name    = std::string(settings::kBeamsBandStrandPitch),
         .notes   = "Spacing between strands in beam widths",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {2.2}}}},
        {.name    = std::string(settings::kBeamsBandFillAlpha),
         .notes   = "Opacity for band fill ribbons",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.85}}}},
        {.name    = std::string(settings::kBeamsStubWidthOfBeam),
         .notes   = "Stub width factor relative to beam",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1.35}}}},
        {.name    = std::string(settings::kBeamsStubMinOfLine),
         .notes   = "Minimum stub length in line heights",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.9}}}},
        {.name    = std::string(settings::kBeamsMarginKerf),
         .notes   = "Kerf margin fraction",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.04}}}},
        {.name    = std::string(settings::kBeamsBypassDepthPerDoc),
         .notes   = "Z-depth step for bypass routing",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {-20.0}}}},
        {.name    = std::string(settings::kBeamsBypassDepthLimit),
         .notes   = "Max Z-depth limit for bypasses",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {-120.0}}}},
        {.name    = "beams.curveHandleShare",
         .notes   = "Endpoint tangent reach as a fraction of horizontal "
                    "separation; bounded 0.05 to 0.45",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.3}}}},
        {.name  = "beams.inactiveLinkAlpha",
         .notes = "Other link opacity while one link is selected; bounded 0.15 "
                  "to 0.8",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.70}}}},
        {.name    = "beams.curveWeight",
         .notes   = "Positive rational weight of the inner NURBS controls; "
                    "bounded 0.25 to 4",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1.0}}}},
        {.name    = "beams.gatheringShare",
         .notes   = "Each endset hub's fraction of the gap; bounded 0.1 to 0.4",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.32}}}},
        {.name    = "beams.curveSegments",
         .notes   = "Bounded NURBS subdivisions per ribbon, 8 to 256",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{32}}}}},
        {.name    = std::string(settings::kBeamsLoomBundlingEnabled),
         .notes   = "Whether loom cables bundle together",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kBeamsLoomAlpha),
         .notes   = "Base opacity for loom cables",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.35}}}},
        {.name    = std::string(settings::kBeamsLoomHoverAlpha),
         .notes   = "Hovered opacity for loom cables",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1.0}}}},
        {.name = std::string(settings::kBeamsZFightJitterAmplitude),
         .notes =
             "Deterministic per-beam Z nudge amplitude to reduce z-fighting "
             "between crossing beams",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.6}}}},
        {.name    = std::string(settings::kBeamsActiveZBoost),
         .notes   = "Z boost for the active/selected link's beam",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {4.0}}}},
        {.name    = std::string(settings::kZigzagCellHorizontalPaddingPx),
         .notes   = "Horizontal cell padding in px",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {8.0}}}},
        {.name    = std::string(settings::kZigzagCellVerticalPaddingPx),
         .notes   = "Vertical cell padding in px",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {6.0}}}},
        {.name    = std::string(settings::kZigzagCellBandGapPx),
         .notes   = "Gap between cell bands in pixels",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {4.0}}}},
        {.name    = std::string(settings::kZigzagContentMaxWidthPx),
         .notes   = "Max width in content projection",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {260.0}}}},
        {.name    = std::string(settings::kZigzagTopologyMaxWidthPx),
         .notes   = "Max width in topology projection",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {140.0}}}},
        {.name    = std::string(settings::kZigzagRankClearancePx),
         .notes   = "Clearance between perpendicular ranks",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {24.0}}}},
        {.name    = std::string(settings::kZigzagHudHorizontalPaddingPx),
         .notes   = "HUD horizontal padding",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {16.0}}}},
        {.name    = std::string(settings::kZigzagHudVerticalPaddingPx),
         .notes   = "HUD vertical padding",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {8.0}}}},
        {.name    = std::string(settings::kZigzagHudColumnGapPx),
         .notes   = "HUD gap between columns",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {8.0}}}},
        {.name    = std::string(settings::kZigzagConnectionBeamWidthPx),
         .notes   = "Connection beam line width",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {4.0}}}},
        {.name    = std::string(settings::kZigzagMinReadableTextPx),
         .notes   = "Smallest on-screen line of embedded card text, in pixels",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{
                          ZigzagPresentationConfig{}.minReadableTextPx}}}}},
        {.name    = std::string(settings::kBridgeCellRadius),
         .notes   = "Discovery and visual neighborhood cell radius",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{3}}}}},
        {.name    = std::string(settings::kBridgeBackgroundDepthZ),
         .notes   = "Background continuum depth Z",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {-40.0}}}},
        {.name    = std::string(settings::kBridgeBackgroundOpacity),
         .notes   = "Background continuum opacity",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.85}}}},
        {.name    = std::string(settings::kBridgeSatelloidAlignment),
         .notes   = "Collinear satelloid alignment enabled",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kBridgeSatelloidTether),
         .notes   = "Tenuous parent tether enabled",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kBridgeSatelloidMass),
         .notes   = "Satelloid physical mass",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1.0}}}},
        {.name    = std::string(settings::kBridgeSatelloidGap),
         .notes   = "Satelloid clearance gap in px",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {12.0}}}},
        {.name    = std::string(settings::kBridgeSatelloidWidth),
         .notes   = "Satelloid default cell width in px",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {24.0}}}},
        {.name    = std::string(settings::kBridgeSatelloidHeight),
         .notes   = "Satelloid default cell height in px",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {14.0}}}},
        {.name    = std::string(settings::kBridgeTetherControlDepth),
         .notes   = "Tether curve control depth Z",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {-20.0}}}},
        {.name    = std::string(settings::kBridgeTetherSegments),
         .notes   = "Tether curve tessellation segments",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{16}}}}},
        {.name    = std::string(settings::kBridgeTetherDepthThreshold),
         .notes   = "Tether depth activation threshold",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {-5.0}}}},
        {.name    = std::string(settings::kBridgeTetherColour),
         .notes   = "Tether RGBA hexadecimal colour",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          0x38BDF844U)}}}},
        {.name    = std::string(settings::kBridgeLoomBundling),
         .notes   = "Transclusion loom volumetric ribbon bundling enabled",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kBridgeLoomAlpha),
         .notes   = "Transclusion loom ribbon base alpha",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.35}}}},
        {.name    = std::string(settings::kBridgeLoomHoverAlpha),
         .notes   = "Transclusion loom ribbon hover alpha",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1.0}}}},
    };
    break;

  case SystemDocKind::Settings:
    specs = {
        {.name    = std::string(settings::kFontSize),
         .notes   = "Base text point size",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {16.0}}}},
        {.name    = std::string(settings::kFontFamily),
         .notes   = "Default typeface family name",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Monospace"}}}}},
        {.name    = std::string(settings::kLineHeight),
         .notes   = "Line spacing multiplier",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1.4}}}},
        {.name    = std::string(settings::kAutoSaveSeconds),
         .notes   = "Interval in seconds between auto-saves",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{5}}}}},
        {.name  = std::string(settings::kPublicationPollSeconds),
         .notes = "Positive seconds between signed publication checks; read at "
                  "startup",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{30}}}}},
        {.name    = std::string(settings::kTheme),
         .notes   = "Active UI theme name",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"system"}}}}},
        {.name    = std::string(settings::kPagePaperColour),
         .notes   = "Document paper colour, packed RGBA8 (red in high byte)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{0xFFFFFFFFU}}}}},
        {.name    = std::string(settings::kPageInkColour),
         .notes   = "Document ink colour, packed RGBA8 (red in high byte)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{0x000000FFU}}}}},
        {.name  = std::string(settings::kThemeBackground),
         .notes = "Theme background color (RGB as 3 floats 0..1 or 3 integers "
                  "0..255)",
         .schemas = {{.expectedTypes = {"float", "float", "float"},
                      .defaultValues = {0.1, 0.1, 0.1}},
                     {.expectedTypes = {"integer", "integer", "integer"},
                      .defaultValues = {std::int64_t{26}, std::int64_t{26},
                                        std::int64_t{26}}}}},
        {.name    = std::string(settings::kVortexWorkerThreads),
         .notes   = "Vortex worker thread count for data-parallel execution; 0 "
                    "probes hardware_concurrency, 1 is caller-only",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{0}}}}},
        {.name    = std::string(settings::kVortexParallelThreshold),
         .notes   = "Minimum element count before Vortex data-parallel "
                    "map/filter/fold fans across workers; smaller arrays run "
                    "serially",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{1024}}}}},
        {.name  = std::string(settings::kVortexOrParallelSearch),
         .notes = "Opt-in: run vprolog OR-parallel logic search across worker "
                  "contexts (independent goals on private arenas, merged by "
                  "submission index). Default off; serial search is unchanged",
         .schemas = {{.expectedTypes = {"boolean"}, .defaultValues = {false}}}},
        {.name    = std::string(settings::kVortexStdlibSource),
         .notes   = "Startup-only Vortex stdlib source: 'image' requires the "
                    "prebuilt store image, 'cpp' forces the C++ bootstrap, "
                    "'imagethencpp' (default) tries the image then falls back. "
                    "Read once before the first Vortex context; later changes "
                    "do not re-source the library",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"imagethencpp"}}}}},
        {.name = std::string(settings::kVortexModuleMaxClosureCells),
         .notes =
             "Role: the most cells one module's closure walk and promotion "
             "may copy (unit: cells); a module that needs more is refused. "
             "The walk and the copy are linear in cells",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {static_cast<std::int64_t>(
                   zigzag::vortex::RuntimeLimits{}.moduleMaxClosureCells)}}}},
        {.name = std::string(settings::kVortexModuleMaxCompilerClosureCells),
         .notes =
             "Role: the same bound as vortex.module.max_closure_cells for the "
             "self-hosted compiler's own modules (paths under std:compiler:), "
             "whose emitters are several times an ordinary module's size "
             "(unit: cells)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}
                              .moduleMaxCompilerClosureCells)}}}},
        {.name = std::string(settings::kVortexModuleMaxManifestBytes),
         .notes =
             "Role: the largest module manifest read (unit: bytes); bounds "
             "decoding before anything is allocated",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {static_cast<std::int64_t>(
                   zigzag::vortex::RuntimeLimits{}.moduleMaxManifestBytes)}}}},
        {.name = std::string(settings::kVortexModuleMaxDescriptorRecords),
         .notes =
             "Role: the most descriptor records one module may carry (unit: "
             "records); bounds the preflight work per module",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}
                              .moduleMaxDescriptorRecords)}}}},
        {.name  = std::string(settings::kVortexModuleMaxDependencies),
         .notes = "Role: the most modules one module may depend on (unit: "
                  "modules); preflight is one id lookup per dependency",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {static_cast<std::int64_t>(
                   zigzag::vortex::RuntimeLimits{}.moduleMaxDependencies)}}}},
        {.name = std::string(settings::kVortexAbiMaxHandles),
         .notes =
             "Role: live handle slots per module ABI context (unit: slots); "
             "16 bytes per slot, 16 MiB at the default",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}.abiMaxHandles)}}}},
        {.name  = std::string(settings::kVortexAbiMaxScopeDepth),
         .notes = "Role: open scopes and streams per module ABI context (unit: "
                  "LIFO entries); each holds one choice-point snapshot and one "
                  "pooled cursor",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}.abiMaxScopeDepth)}}}},
        {.name    = std::string(settings::kVortexAbiReclaimCells),
         .notes   = "Role: cells a module ABI context may mint after its last "
                    "collection before it collects again (unit: cells); a "
                    "collection costs O(cells + links)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}.abiReclaimCells)}}}},
        {.name    = std::string(settings::kVortexCallMaxFuel),
         .notes   = "Role: arena work one top-level module ABI call may spend "
                    "before it stops with a budget fault (unit: fuel)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}.callMaxFuel)}}}},
        {.name  = std::string(settings::kVortexCallMaxCells),
         .notes = "Role: cells one module ABI call may mint above the count at "
                  "its entry (unit: cells)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}.callMaxCells)}}}},
        {.name = std::string(settings::kVortexCallMaxScratchBytes),
         .notes =
             "Role: scratch text one module ABI call may add (unit: bytes)",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {static_cast<std::int64_t>(
                   zigzag::vortex::RuntimeLimits{}.callMaxScratchBytes)}}}},
        {.name  = std::string(settings::kVortexCallMaxDepth),
         .notes = "Role: activation frames one module ABI call may nest (unit: "
                  "frames); a logic query runs under the raised logic limits "
                  "instead",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}.callMaxDepth)}}}},
        {.name    = std::string(settings::kVortexCallMaxCycles),
         .notes   = "Role: VM steps one host call of a Vortex routine may take "
                    "before it stops with a budget fault (unit: VM steps)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::RuntimeLimits{}.callMaxCycles)}}}},
        {.name  = std::string(settings::kVortexGoalMaxIterations),
         .notes = "Role: how many times one std:goal while or until loop "
                  "re-enters its condition (unit: iterations)",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {static_cast<std::int64_t>(
                   zigzag::vortex::RuntimeLimits{}.goalMaxIterations)}}}},
        {.name = std::string(settings::kVortexMeshMaxArtifactNodes),
         .notes =
             "Role: the most cells, and the most instructions, one sealed "
             "mesh artifact may hold (unit: nodes); decode memory is linear "
             "in nodes",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {static_cast<std::int64_t>(
                   zigzag::vortex::RuntimeLimits{}.meshMaxArtifactNodes)}}}},
        {.name    = std::string(settings::kVqlShapeMaxRules),
         .notes   = "Most rules one expanded VQL shape may hold, counting the "
                    "rules of shapes it names; a larger shape is refused",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::defaultShapeMaxRules)}}}},
        {.name    = std::string(settings::kVqlShapeMaxDepth),
         .notes   = "Deepest nest of VQL shapes inside shapes; a deeper one is "
                    "refused",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::defaultShapeMaxDepth)}}}},
        {.name    = std::string(settings::kVqlPathMaxSteps),
         .notes   = "Most steps one rootless VQL path (a functor such as "
                    "/+d.fwd[1]) may hold; a longer one is refused when it is "
                    "made and when it is walked",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::defaultPathMaxSteps)}}}},
        {.name    = std::string(settings::kVqlReclaimTriggerCells),
         .notes   = "Cells a VQL session's arena may grow by, above what the "
                    "last collection left, before it is collected again: "
                    "the cells that no variable, result or held handle "
                    "reaches are dropped and the rest close the gap. Held "
                    "cell numbers from earlier queries are not roots",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::defaultReclaimTriggerCells)}}}},
        {.name    = std::string(settings::kVqlHeldClosureMaxNodes),
         .notes   = "Role: the most cells one held closure may be copied into, "
                    "counting every closure nested in it and a lens's put "
                    "callback (unit: cells; a plain closure is 17 to 59). A "
                    "closure that would need more is refused naming the cell "
                    "where the limit was hit and the query keeps its program. "
                    "It bounds memory and the capture walk, not how deep "
                    "closures nest. A value of zero or less is ignored and the "
                    "default is used",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::defaultHeldClosureNodes)}}}},
        {.name    = std::string(settings::kVagentReadyPerMessage),
         .notes   = "Consecutive mailbox services before one local wake is "
                    "forced; bounds P4 wake starvation (actor-executor §4.1)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          zigzag::vortex::mesh::kDefaultReadyPerMessage)}}}},
        {.name    = std::string(settings::kVagentJournalSize),
         .notes   = "Bound on the d.seen percept-journal ringrank",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{64}}}}},
        {.name    = std::string(settings::kVagentConditionTurnFuel),
         .notes   = "Aggregate condition fuel budget per executor turn",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{256}}}}},
        {.name    = std::string(settings::kVagentMaxIntentions),
         .notes   = "Suspended-intention record bound per agent",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{32}}}}},
        {.name    = std::string(settings::kVagentMaxTimers),
         .notes   = "Outstanding wait/await timer bound per agent",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{16}}}}},
        {.name    = std::string(settings::kVagentMaxPending),
         .notes   = "Pending internal-event bound per agent",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{64}}}}},
        {.name    = std::string(settings::kVagentMaxHostDeliveries),
         .notes   = "Queued host-step deliveries bound per agent",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{64}}}}},
        {.name    = std::string(settings::kVagentMaxClausesPerPredicate),
         .notes   = "Clause-bank bound per event/predicate symbol",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{64}}}}},
        {.name    = std::string(settings::kVagentMaxClausesPerGoal),
         .notes   = "Clause-bank bound per goal symbol",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{64}}}}},
        {.name    = std::string(settings::kVagentReclaimDeadline),
         .notes   = "Pump ticks before a stopped actor's grant is reclaimed",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{64}}}}},
        {.name    = std::string(settings::kVagentMaxLiveCells),
         .notes   = "Default grant live-cell ceiling when the spawn request "
                    "carries none; 0 leaves the grant unbounded",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{0}}}}},
        {.name    = std::string(settings::kVagentCompactEvery),
         .notes   = "Turns between post-commit arena compactions; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{64}}}}},
        {.name    = std::string(settings::kVagentMaxActors),
         .notes   = "vagent: agents per runtime; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{128}}}}},
        {.name    = std::string(settings::kVagentMaxMailbox),
         .notes   = "vagent: queued messages per agent; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{128}}}}},
        {.name    = std::string(settings::kVagentMaxDeliveries),
         .notes   = "vagent: outstanding sends per runtime; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{4096}}}}},
        {.name = std::string(settings::kVagentValueOperations),
         .notes =
             "vagent: operations allowed in one value checkpoint; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{65536}}}}},
        {.name    = std::string(settings::kVagentBeliefEventDepth),
         .notes   = "vagent: settle rounds per turn; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{16}}}}},
        {.name    = std::string(settings::kVagentConditionFuel),
         .notes   = "vagent: VM steps granted to each where or await-guard "
                    "condition; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{1000}}}}},
        {.name    = std::string(settings::kVagentMaintainBackoff),
         .notes   = "vagent: seconds before a maintain intention is re-adopted "
                    "after its restorer failed or was dropped",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {30.0}}}},
        {.name = std::string(settings::kVagentMaintainBackoffMs),
         .notes =
             "vagent: milliseconds before a maintain intention is re-adopted "
             "after its restorer failed or was dropped",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{30000}}}}},
        {.name    = std::string(settings::kVagentSendRetries),
         .notes   = "vagent: redeliveries before an unanswered send is "
                    "abandoned; zero disables retry",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{5}}}}},
        {.name  = std::string(settings::kVagentSendRetryInterval),
         .notes = "vagent: seconds between redeliveries of an unanswered send",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {1.0}}}},
        {.name = std::string(settings::kVagentSendRetryIntervalMs),
         .notes =
             "vagent: milliseconds between redeliveries of an unanswered send",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{1000}}}}},
        {.name    = std::string(settings::kVagentRenewFraction),
         .notes   = "vagent: fraction of a lease that elapses before renewal "
                    "starts; range 0 to 1 exclusive",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.8}}}},
        {.name  = std::string(settings::kVagentMaxInstructions),
         .notes = "vagent: per-turn instruction budget granted to each agent; "
                  "positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{10'000'000}}}}},
        {.name    = std::string(settings::kVagentSpawnStamp),
         .notes   = "vagent: fixed hashcash stamp for host-issued spawns",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"vagent-local-spawn"}}}}},
        {.name    = std::string(settings::kVagentMaxSources),
         .notes   = "vagent: positive epistemic source admission bound; "
                    "cell/fuel grants still apply",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicMaxSources}}}},
        {.name  = std::string(settings::kVagentMaxCandidates),
         .notes = "vagent: positive epistemic query candidate admission bound; "
                  "cell/fuel grants still apply",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicMaxCandidates}}}},
        {.name    = std::string(settings::kVagentScopeDepth),
         .notes   = "vagent: positive schema and value nesting a scoped "
                    "epistemic query may admit; cell/fuel grants still apply",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicScopeDepth}}}},
        {.name    = std::string(settings::kVagentNestedScopes),
         .notes   = "vagent: positive count of scoped epistemic evaluations "
                    "an actor may hold open at once, nesting included",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicNestedScopes}}}},
        {.name  = std::string(settings::kVagentEpistemicHistory),
         .notes = "vagent: positive count of records retained per (principal, "
                  "key) support; current and pinned records are never excised",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultEpistemicHistory}}}},
        {.name = std::string(settings::kVagentEpistemicDedup),
         .notes =
             "vagent: positive count of (incarnation, event ID, digest) "
             "entries per source profile; the replay horizon for exact retries",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultEpistemicDedup}}}},
        {.name    = std::string(settings::kVagentEpistemicKeysPerSource),
         .notes   = "vagent: positive count of keys one source principal may "
                    "support on one predicate",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicKeysPerSource}}}},
        {.name    = std::string(settings::kVagentEpistemicIngressQueue),
         .notes   = "vagent: positive count of checked observations queued for "
                    "one actor",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicIngressQueue}}}},
        {.name  = std::string(settings::kVagentEpistemicIngressQueuePerSource),
         .notes = "vagent: positive count of queued observations one source "
                  "principal may hold",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicIngressQueuePerSource}}}},
        {.name    = std::string(settings::kVagentEpistemicOutcomeLog),
         .notes   = "vagent: positive count of ingestion outcomes the host log "
                    "keeps per source of an actor",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicOutcomeLog}}}},
        {.name  = std::string(settings::kVagentEpistemicCells),
         .notes = "vagent: positive ceiling on the epistemic cells an actor "
                  "keeps, below vagent.value_operations so a full budget "
                  "still checkpoints",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultEpistemicCells}}}},
        {.name    = std::string(settings::kVagentEpistemicIngestPerWake),
         .notes   = "vagent: positive count of ingestion turns one wake runs "
                    "before the pump serves other actors",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicIngestPerWake}}}},
        {.name    = std::string(settings::kVagentEpistemicArenaSlots),
         .notes   = "vagent: arena slots past which ingestion refuses "
                    "ArenaExhausted until a checkpoint and resume reclaims "
                    "them",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicArenaSlots}}}},
        {.name    = std::string(settings::kVagentEpistemicHealthHalfLife),
         .notes   = "vagent: counted events over which a source's refusal "
                    "fraction forgets half of its history, 1 to 1000000. The "
                    "state is indexed by events, so a source that reports once "
                    "an hour stays SUSPECT for about 64 hours after it is "
                    "repaired at the default; only a reset shortens that. A "
                    "value below the per-source queue share logs a warning "
                    "because notes then apply out of order by up to 2^(share / "
                    "half-life). An invalid health setting keeps the defaults "
                    "for the whole epistemic block",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicHealthHalfLife}}}},
        {.name  = std::string(settings::kVagentEpistemicSuspectFraction),
         .notes = "vagent: fraction in (0, 1] of a source's counted outcomes "
                  "that were unusable at or above which it reads SUSPECT. "
                  "Counted outcomes are refusals decided on the device's own "
                  "signed fields (including its signed times and epoch); "
                  "refusals decided on the host's clock mapping or on the "
                  "path (stale delivery, mapping mismatch, mapping "
                  "regression) are not counted. Between 15% and 25% the "
                  "state is noisy by nature",
         .schemas =
             {{.expectedTypes = {"float"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicSuspectFraction}}}},
        {.name  = std::string(settings::kVagentEpistemicSuspectMinEvents),
         .notes = "vagent: estimator weight (not a count of events) below "
                  "which the refusal fraction does not decide. At most 90% "
                  "of 1 / (1 - 2^(-1 / half-life)), 42 at the default "
                  "half-life",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicSuspectMinEvents}}}},
        {.name  = std::string(settings::kVagentEpistemicHealthReplayRing),
         .notes = "vagent: counted refusal sequences remembered per stream "
                  "above its high-water mark, 1 to 4096, so a replayed "
                  "refusal counts once",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicHealthReplayRing}}}},
        {.name  = std::string(settings::kVagentEpistemicHealthSequenceGap),
         .notes = "vagent: how far above its stream's mark a dropped "
                  "reading's sequence may sit and still be credited as "
                  "accepted, 1 to 2147483647",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicHealthSequenceGap}}}},
        {.name    = std::string(settings::kVagentEpistemicHealthPending),
         .notes   = "vagent: health actions queued per actor, 1 to 4096",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicHealthPending}}}},
        {.name  = std::string(settings::kVagentEpistemicHealthPendingPerGrant),
         .notes = "vagent: health actions queued per grant on one actor, "
                  "1 to health_pending",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicHealthPendingPerGrant}}}},
        {.name    = std::string(settings::kVagentEpistemicControlPerWake),
         .notes   = "vagent: control turns one wake may run before yielding to "
                    "other actors, 1 to 1000000",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicControlPerWake}}}},
        {.name    = std::string(settings::kVagentEpistemicHealthReasons),
         .notes   = "vagent: operator health reason bound parameter R, 2 to "
                    "16; operators hold at most R - 1 reasons, separate from "
                    "device (vagent.epistemic_health_device_reasons) and "
                    "evidence (vagent.epistemic_health_evidence_reasons) "
                    "reasons (A21)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicHealthReasons}}}},
        {.name = std::string(settings::kVagentEpistemicHealthDeviceReasons),
         .notes =
             "vagent: live device-origin health reasons kept per source, 1 to "
             "8, separate from operator and evidence reasons (A21)",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicHealthDeviceReasons}}}},
        {.name = std::string(settings::kVagentEpistemicHealthEvidenceReasons),
         .notes =
             "vagent: live evidence-origin health reasons kept per source, 1 "
             "to 8 (default 3 per Q8), separate from operator and device "
             "reasons",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicHealthEvidenceReasons}}}},
        {.name    = std::string(settings::kVagentEpistemicHealthActions),
         .notes   = "vagent: health audit entries kept per source, 2 to 64",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicHealthActions}}}},
        {.name = std::string(settings::kVagentEpistemicReportIntervalMs),
         .notes =
             "vagent: milliseconds, 0 to 3600000, between committed sensor "
             "health reports per source; 0 disables rate limiting (S-11)",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicReportIntervalMs}}}},
        {.name    = std::string(settings::kVagentEpistemicSignedMessageBytes),
         .notes   = "vagent: largest signed ingress message, in bytes, 1024 to "
                    "65536; an "
                    "observation is under 1 KiB",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          vagent::runtime::kDefaultSignedMessageBytes)}}}},
        {.name    = std::string(settings::kVagentEpistemicDelegationCache),
         .notes   = "vagent: validated delegation chains kept for signed "
                    "ingress, 16 to "
                    "4096",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {static_cast<std::int64_t>(
                          vagent::runtime::kDefaultDelegationCache)}}}},
        {.name  = std::string(settings::kVagentEpistemicVerifyPerPeer),
         .notes = "vagent: signed messages one transport peer may have "
                  "verified each "
                  "second, 10 to 100000; at about 133 us a verify, 500 is "
                  "about 7% of one core",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultVerifyPerPeer}}}},
        {.name = std::string(settings::kVagentEpistemicWallRollbackMs),
         .notes =
             "vagent: milliseconds the host wall clock may step back before "
             "delegated keys refuse ClockUnsynchronised, 10 to 3600000",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultWallRollbackMs}}}},
        {.name = std::string(settings::kVagentEpistemicIncarnationStep),
         .notes =
             "vagent: the largest incarnation advance a signed-incarnation "
             "binding takes from a verified message, 1 to 2147483648",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultIncarnationStep}}}},
        {.name  = std::string(settings::kVagentEpistemicClockDriftPpm),
         .notes = "vagent: parts per million a device clock may drift when its "
                  "binding names no bound, 0 to 10000; it widens a mapping's "
                  "uncertainty with the time since its anchor",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultClockDriftPpm}}}},
        {.name = std::string(settings::kVagentEpistemicClockRepairFraction),
         .notes =
             "vagent: fraction in [0.05, 0.95] of the tightest bound a "
             "source's predicates set on uncertainty at which the host asks "
             "the device to pair its clock again",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues =
                          {vagent::runtime::kDefaultClockRepairFraction}}}},
        {.name    = std::string(settings::kVagentEpistemicClockPairIntervalMs),
         .notes   = "vagent: milliseconds, 100 to 3600000, between the clock "
                    "challenges the host starts for one source",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultClockPairIntervalMs}}}},
        {.name = std::string(settings::kVagentEpistemicClockPairTimeoutMs),
         .notes =
             "vagent: milliseconds, 10 to 60000, a clock challenge waits for "
             "its reply; a later reply is refused, and the wait bounds the "
             "pairing's initial uncertainty",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultClockPairTimeoutMs}}}},
        {.name = std::string(settings::kVagentEpistemicWallSyncUncertaintyMs),
         .notes =
             "vagent: milliseconds, 0 to 60000, the host wall clock may "
             "differ from true time. Every wall-basis clock mapping carries "
             "it, so a wall predicate must allow more uncertainty than this",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultWallSyncUncertaintyMs}}}},
        {.name = std::string(settings::kVagentEpistemicMaxPathLatenessMs),
         .notes =
             "vagent: milliseconds, 10 to 600000, a heartbeat or report may "
             "reach the host after it was sent before it counts as late",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultMaxPathLatenessMs}}}},
        {.name = std::string(settings::kVagentEpistemicTimeClassHalfLife),
         .notes =
             "vagent: readings over which a source's time-class fraction "
             "halves its memory, 8 to 4096. The fraction (stale, "
             "future-sent and late readings among those the host could place "
             "in time) is a log warning and a diagnostic, never a reason",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultTimeClassHalfLife}}}},
        {.name  = std::string(settings::kVagentEpistemicTimeSuspectFraction),
         .notes = "vagent: time-class fraction in [0.01, 1] at or above which "
                  "the host logs that one source's clock looks wrong while "
                  "fewer than the common-cause number of its peers do",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues =
                          {vagent::runtime::kDefaultTimeSuspectFraction}}}},
        {.name  = std::string(settings::kVagentEpistemicCommonCauseSources),
         .notes = "vagent: sources, 1 to 128, whose agreeing time faults point "
                  "to a clock they share (one time server, GPS jamming) "
                  "rather than to one device",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultCommonCauseSources}}}},
        {.name    = std::string(settings::kVagentEpistemicCommonCauseWindowMs),
         .notes   = "vagent: milliseconds, 100 to 3600000, within which that "
                    "many sources must hit a counted signed-time refusal for "
                    "the host to log a shared device time source",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultCommonCauseWindowMs}}}},
        {.name = std::string(settings::kVagentEpistemicClockLineage),
         .notes =
             "vagent: segments, 2 to 64, of steady-clock history an agent "
             "keeps for rebasing old readings across restarts and suspends. "
             "A segment costs 11 cells, and a reading whose segment was "
             "evicted can no longer be rebased",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultClockLineage}}}},
        {.name = std::string(settings::kVagentEpistemicSteadyDriftPpm),
         .notes =
             "vagent: parts per million, 0 to 10000, the host's steady clock "
             "may drift from real time. It widens the allowance with which a "
             "change in the wall-minus-steady offset counts as a jump and "
             "the uncertainty of a rebased reading",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultSteadyDriftPpm}}}},
        {.name = std::string(settings::kVagentEpistemicHeartbeatFloorMs),
         .notes =
             "vagent: milliseconds, 10 to 60000, the least any duration of a "
             "source binding (its lifetime, heartbeat or per-predicate data "
             "interval) may be. A device states its own intervals, so the "
             "floor keeps one from asking the host for a timer storm",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultHeartbeatFloorMs}}}},
        {.name  = std::string(settings::kVagentEpistemicFreezeMinReadings),
         .notes = "vagent: readings, 2 to 4096, a stream must hold inside its "
                  "freeze window for a declared excitation to judge it, so a "
                  "window with one reading decides nothing. The readings come "
                  "from the retained history, so this should be <= "
                  "vagent.epistemic_history for single-key streams (default 4)",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultFreezeMinReadings}}}},
        {.name  = std::string(settings::kVagentEpistemicFreezeMajority),
         .notes = "vagent: share in [0.1, 1] of the judged streams of a "
                  "declared excitation that, all unmoved, leaves the "
                  "declaration unconfirmed and flags none: the likelier "
                  "cause is an actuator that did not act",
         .schemas =
             {{.expectedTypes = {"float"},
               .defaultValues = {vagent::runtime::kDefaultFreezeMajority}}}},
        {.name = std::string(settings::kVagentEpistemicSequenceGapNote),
         .notes =
             "vagent: sequences, 1 to 2147483648, a gap above which between "
             "one issuer's consecutive verified sequences is counted as a "
             "host diagnostic. Gaps are expected: the sequence space is "
             "shared by every kind of message the issuer sends",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultSequenceGapNote}}}},
        {.name    = std::string(settings::kVagentEpistemicGateHalfLife),
         .notes   = "vagent: counted tested events over which a source's fast "
                    "residual-gate rejection fraction halves its memory, 1 to "
                    "1000000 (I4-D1 section 7.2)",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicGateHalfLife}}}},
        {.name  = std::string(settings::kVagentEpistemicGateSuspectFraction),
         .notes = "vagent: fast gate rejection fraction in (0, 1] at or above "
                  "which a record reads SUSPECT",
         .schemas =
             {{.expectedTypes = {"float"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicGateSuspectFraction}}}},
        {.name  = std::string(settings::kVagentEpistemicGateSuspectMinEvents),
         .notes = "vagent: fast gate estimator weight below which the suspect "
                  "fraction does not decide, 1 to floor(0.9 * weight_cap)",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicGateSuspectMinEvents}}}},
        {.name  = std::string(settings::kVagentEpistemicGateFaultFraction),
         .notes = "vagent: fast gate rejection fraction in "
                  "(gate_suspect_fraction, 1] required with the slow pair to "
                  "latch FAULTED",
         .schemas =
             {{.expectedTypes = {"float"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicGateFaultFraction}}}},
        {.name  = std::string(settings::kVagentEpistemicGateFaultMinEvents),
         .notes = "vagent: fast gate estimator weight required for FAULTED, "
                  "gate_suspect_min_events to floor(0.9 * weight_cap)",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicGateFaultMinEvents}}}},
        {.name  = std::string(settings::kVagentEpistemicGateSlowHalfLife),
         .notes = "vagent: counted tested events over which a source's slow "
                  "residual-gate rejection fraction halves its memory, 8 * "
                  "gate_half_life to 1000000",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicGateSlowHalfLife}}}},
        {.name  = std::string(settings::kVagentEpistemicGateSlowFraction),
         .notes = "vagent: slow gate rejection fraction in "
                  "(gate_suspect_fraction, 1] required with the fast pair to "
                  "latch FAULTED",
         .schemas =
             {{.expectedTypes = {"float"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicGateSlowFraction}}}},
        {.name  = std::string(settings::kVagentEpistemicGateSlowMinEvents),
         .notes = "vagent: slow gate estimator weight required for FAULTED, "
                  "1 to floor(0.9 * slow_weight_cap)",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicGateSlowMinEvents}}}},
        {.name    = std::string(settings::kVagentEpistemicLedgerCap),
         .notes   = "vagent: active label ledger entries per (source, domain, "
                    "calibration_epoch), 1 to 1024",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {vagent::runtime::kDefaultEpistemicLedgerCap}}}},
        {.name  = std::string(settings::kVagentEpistemicLedgerGlobalCap),
         .notes = "vagent: active label ledger entries actor-wide, ledger_cap "
                  "to 4096",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicLedgerGlobalCap}}}},
        {.name  = std::string(settings::kVagentEpistemicTokenCap),
         .notes = "vagent: live commit-point verification tokens held "
                  "actor-wide, 1 to 512",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultEpistemicTokenCap}}}},
        {.name = std::string(settings::kVagentEpistemicTokenRetentionTurns),
         .notes =
             "vagent: committed actor turns a commit-point verification token "
             "is retained, 2 to 1000000 and >= verify_pending_life_turns + "
             "verify_retransmit_bound_turns",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::kDefaultEpistemicTokenRetentionTurns}}}},
        {.name = std::string(settings::kVagentEpistemicVerifyPendingLifeTurns),
         .notes =
             "vagent: committed actor turns a pending verification request may "
             "remain active, 1 to 500000",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues =
                          {
                              vagent::runtime::
                                  kDefaultEpistemicVerifyPendingLifeTurns}}}},
        {.name =
             std::string(settings::kVagentEpistemicVerifyRetransmitBoundTurns),
         .notes = "vagent: committed actor turns reserved for verification "
                  "retransmission, 1 to 500000",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues =
                   {vagent::runtime::
                        kDefaultEpistemicVerifyRetransmitBoundTurns}}}},
        {.name  = std::string(settings::kVagentAdmissionPauseMs),
         .notes = "vagent: milliseconds `pauseAdmission` closes an actor's "
                  "door for when it is not given a ttl, 1000 to 600000. The "
                  "pause lapses by itself, so a forgotten one cannot close "
                  "a source for ever; `upgradeQuiescing` renews it across "
                  "its drain",
         .schemas =
             {{.expectedTypes = {"integer"},
               .defaultValues = {vagent::runtime::kDefaultAdmissionPauseMs}}}},
        {.name    = std::string(settings::kVagentTuiBorders),
         .notes   = "vagent tui: border glyphs; rounded, single or ascii. "
                    "Unset picks unicode where the locale is UTF-8",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"rounded"}}}}},
        {.name    = std::string(settings::kVagentTuiHistorySize),
         .notes   = "vagent tui: command and query history entries kept; "
                    "positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{100}}}}},
        {.name    = std::string(settings::kVagentTuiSplitThreshold),
         .notes   = "vagent tui: terminal columns from which the registry "
                    "and work surface share the screen; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{110}}}}},
        {.name    = std::string(settings::kVagentTuiMaxLogEntries),
         .notes   = "vagent tui: action log entries kept; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{500}}}}},
        {.name    = std::string(settings::kVagentTuiQuerySolutionLimit),
         .notes   = "vagent tui: solutions one REPL query resolves into its "
                    "page buffer; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{50}}}}},
        {.name    = std::string(settings::kVagentTuiInspectDepth),
         .notes   = "vagent tui: deepest compound term the belief view "
                    "renders; positive",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{32}}}}},
    };
    // Every bound with a row in limits.hpp: the registry is the one place a
    // key, its notes and its default are written.
    for (auto &limit : seedLimitSpecs()) {
      const auto existing =
          std::find_if(specs.begin(), specs.end(), [&limit](const auto &spec) {
            return spec.name == limit.name;
          });
      if (existing == specs.end()) {
        specs.push_back(std::move(limit));
      } else {
        *existing = std::move(limit);
      }
    }
    break;

  case SystemDocKind::UI: {
    const LinkPanelConfig panel;
    const OverviewConfig overview;
    const PouchPanelConfig pouchPanel;
    const StorePanelConfig storePanel;
    const UIConfig modals;
    const auto colourSpec = [](std::string_view name, const char *notes,
                               const std::uint32_t colour) {
      return SettingSpec{
          .name    = std::string(name),
          .notes   = notes,
          .schemas = {{.expectedTypes = {"integer"},
                       .defaultValues = {std::int64_t{colour}}}}};
    };
    const auto lengthSpec = [](std::string_view name, const char *notes,
                               const float px) {
      return SettingSpec{.name    = std::string(name),
                         .notes   = notes,
                         .schemas = {{.expectedTypes = {"float"},
                                      .defaultValues = {double{px}}}}};
    };
    specs = {
        lengthSpec(settings::kUiScale, "Positive finite UI geometry scale",
                   modals.uiScale),
        lengthSpec(settings::kUiFontScale, "Positive finite UI font scale",
                   modals.uiFontScale),
        lengthSpec(settings::kUiSafeMarginShare,
                   "Safe-area margin fraction, range 0 to 0.5",
                   modals.uiSafeMarginShare),
        lengthSpec(settings::kUiMinFontPx,
                   "Positive finite minimum readable font size in pixels",
                   modals.uiTheme.type.minFontPx),
        lengthSpec(settings::kUiMinTouchPx,
                   "Positive finite minimum touch target in logical pixels",
                   modals.uiTheme.type.minTouchPx),
        lengthSpec(settings::kSatelloidCardWidthPx,
                   "SatelloidCard preferred width in logical pixels",
                   modals.satelloidCard.widthPx),
        lengthSpec(settings::kSatelloidCardHeightPx,
                   "SatelloidCard preferred height in logical pixels",
                   modals.satelloidCard.heightPx),
        lengthSpec(settings::kSatelloidCardMaxWidthShare,
                   "SatelloidCard maximum share of safe width, range 0.1 to 1",
                   modals.satelloidCard.maxWidthShare),
        lengthSpec(settings::kSatelloidCardMaxHeightShare,
                   "SatelloidCard maximum share of safe height, range 0.1 to 1",
                   modals.satelloidCard.maxHeightShare),
        {.name    = std::string(settings::kSatelloidCardMaxLines),
         .notes   = "SatelloidCard preview line limit, range 1 to 10",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{
                          modals.satelloidCard.maxLines}}}}},
        lengthSpec(settings::kTetherRootWidth,
                   "Root width in logical pixels, range 1 to 24",
                   modals.tether.rootWidthPx),
        lengthSpec(settings::kTetherTipWidth,
                   "Tip width in logical pixels, range 0.5 to root width",
                   modals.tether.tipWidthPx),
        lengthSpec(settings::kTetherSag,
                   "Maximum curve sag in logical pixels, range 0 to 200",
                   modals.tether.sagPx),
        lengthSpec(settings::kTetherSagShare,
                   "Curve sag fraction of distance, range 0 to 0.5",
                   modals.tether.sagShare),
        lengthSpec(
            settings::kTetherPointerRadius,
            "Hollow pointer marker radius in logical pixels, range 3 to 24",
            modals.tether.pointerRadiusPx),
        lengthSpec(
            settings::kTetherPointerGap,
            "Clear gap beyond pointer marker in logical pixels, range 1 to 24",
            modals.tether.pointerGapPx),
        lengthSpec(
            settings::kTetherTexturePeriod,
            "Stationary fibre texture period in logical pixels, range 4 to 128",
            modals.tether.texturePeriodPx),
        lengthSpec(settings::kTetherTextureStrength,
                   "Quiet fibre modulation, range 0 to 0.5",
                   modals.tether.textureStrength),
        {.name    = std::string(settings::kTetherColour),
         .notes   = "Quotation tendril RGBA colour; distinct from persistent "
                    "prism geometry",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{modals.tether.colour}}}}},
        {.name    = std::string(settings::kTetherReducedMotion),
         .notes   = "Follow the pointer directly and complete quotation "
                    "cancellation immediately",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {false}}}},
        lengthSpec(settings::kTetherCardWidthPx,
                   "TetherCard preferred width in logical pixels",
                   modals.tetherCard.widthPx),
        lengthSpec(settings::kTetherCardHeightPx,
                   "TetherCard preferred height in logical pixels",
                   modals.tetherCard.heightPx),
        lengthSpec(settings::kTetherCardMaxWidthShare,
                   "TetherCard maximum share of safe width, range 0.1 to 1",
                   modals.tetherCard.maxWidthShare),
        lengthSpec(settings::kTetherCardMaxHeightShare,
                   "TetherCard maximum share of safe height, range 0.1 to 1",
                   modals.tetherCard.maxHeightShare),
        {.name    = std::string(settings::kTetherCardMaxLines),
         .notes   = "TetherCard preview line limit, range 1 to 10",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{
                          modals.tetherCard.maxLines}}}}},
        lengthSpec(settings::kHullCardWidthPx,
                   "HullCard preferred width in logical pixels",
                   modals.hullCard.widthPx),
        lengthSpec(settings::kHullCardHeightPx,
                   "HullCard preferred height in logical pixels",
                   modals.hullCard.heightPx),
        lengthSpec(settings::kHullCardMaxWidthShare,
                   "HullCard maximum share of safe width, range 0.1 to 1",
                   modals.hullCard.maxWidthShare),
        lengthSpec(settings::kHullCardMaxHeightShare,
                   "HullCard maximum share of safe height, range 0.1 to 1",
                   modals.hullCard.maxHeightShare),
        {.name    = std::string(settings::kHullCardMaxLines),
         .notes   = "HullCard preview line limit, range 1 to 10",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{
                          modals.hullCard.maxLines}}}}},
        lengthSpec(settings::kQuotationModalWidthPx,
                   "Quotation modal preferred width in logical pixels",
                   modals.quotationModal.widthPx),
        lengthSpec(settings::kQuotationModalHeightPx,
                   "Quotation modal preferred height in logical pixels",
                   modals.quotationModal.heightPx),
        lengthSpec(
            settings::kQuotationModalMaxWidthShare,
            "Quotation modal maximum share of safe width, range 0.1 to 1",
            modals.quotationModal.maxWidthShare),
        lengthSpec(
            settings::kQuotationModalMaxHeightShare,
            "Quotation modal maximum share of safe height, range 0.1 to 1",
            modals.quotationModal.maxHeightShare),
        lengthSpec(settings::kEvidenceModalWidthPx,
                   "Evidence modal preferred width in logical pixels",
                   modals.evidenceModal.widthPx),
        lengthSpec(settings::kEvidenceModalHeightPx,
                   "Evidence modal preferred height in logical pixels",
                   modals.evidenceModal.heightPx),
        lengthSpec(settings::kEvidenceModalMaxWidthShare,
                   "Evidence modal maximum share of safe width, range 0.1 to 1",
                   modals.evidenceModal.maxWidthShare),
        lengthSpec(
            settings::kEvidenceModalMaxHeightShare,
            "Evidence modal maximum share of safe height, range 0.1 to 1",
            modals.evidenceModal.maxHeightShare),
        lengthSpec(settings::kTelescopeModalWidthPx,
                   "Telescope modal preferred width in logical pixels",
                   modals.telescopeModal.widthPx),
        lengthSpec(settings::kTelescopeModalHeightPx,
                   "Telescope modal preferred height in logical pixels",
                   modals.telescopeModal.heightPx),
        lengthSpec(
            settings::kTelescopeModalMaxWidthShare,
            "Telescope modal maximum share of safe width, range 0.1 to 1",
            modals.telescopeModal.maxWidthShare),
        lengthSpec(
            settings::kTelescopeModalMaxHeightShare,
            "Telescope modal maximum share of safe height, range 0.1 to 1",
            modals.telescopeModal.maxHeightShare),
        lengthSpec(settings::kHypertimeModalWidthPx,
                   "Hypertime modal preferred width in logical pixels",
                   modals.hypertimeModal.widthPx),
        lengthSpec(settings::kHypertimeModalHeightPx,
                   "Hypertime modal preferred height in logical pixels",
                   modals.hypertimeModal.heightPx),
        lengthSpec(
            settings::kHypertimeModalMaxWidthShare,
            "Hypertime modal maximum share of safe width, range 0.1 to 1",
            modals.hypertimeModal.maxWidthShare),
        lengthSpec(
            settings::kHypertimeModalMaxHeightShare,
            "Hypertime modal maximum share of safe height, range 0.1 to 1",
            modals.hypertimeModal.maxHeightShare),
        lengthSpec(settings::kPouchPanelWidthPx,
                   "Pouch dock preferred width in logical pixels",
                   pouchPanel.widthPx),
        lengthSpec(settings::kPouchPanelMaxWidthShare,
                   "Pouch dock maximum share of safe width, range 0.1 to 1",
                   pouchPanel.maxWidthShare),
        lengthSpec(settings::kPouchPanelMaxHeightShare,
                   "Pouch dock maximum share of safe height, range 0.1 to 1",
                   pouchPanel.maxHeightShare),
        lengthSpec(settings::kStorePanelWidthPx,
                   "Store object panel preferred width in logical pixels",
                   storePanel.widthPx),
        lengthSpec(
            settings::kStorePanelMaxWidthShare,
            "Store object panel maximum share of safe width, range 0.1 to 1",
            storePanel.maxWidthShare),
        lengthSpec(
            settings::kStorePanelMaxHeightShare,
            "Store object panel maximum share of safe height, range 0.1 to 1",
            storePanel.maxHeightShare),
        {.name    = std::string(settings::kOverviewVisible),
         .notes   = "Whether the overview panel is shown",
         .schemas = {{.expectedTypes = {"bool"},
                      .defaultValues = {overview.visible}}}},
        lengthSpec(settings::kOverviewWidthPx, "Overview panel width in pixels",
                   overview.widthPx),
        lengthSpec(settings::kOverviewHeightPx,
                   "Overview panel height in pixels", overview.heightPx),
        lengthSpec(settings::kOverviewLeftPx,
                   "Gap between the overview and the window's left edge",
                   overview.leftPx),
        lengthSpec(settings::kOverviewBottomPx,
                   "Gap between the overview and the window's bottom edge",
                   overview.bottomPx),
        colourSpec(settings::kOverviewBackgroundColour,
                   "Overview background RGBA hexadecimal colour",
                   overview.backgroundColour),
        colourSpec(settings::kOverviewPageColour,
                   "Overview page RGBA hexadecimal colour",
                   overview.pageColour),
        colourSpec(settings::kOverviewViewportColour,
                   "Overview outline of the camera's view, RGBA hexadecimal",
                   overview.viewportColour),
        colourSpec(settings::kOverviewMarkColour,
                   "Overview marks for chosen link places, RGBA hexadecimal",
                   overview.markColour),
        {.name    = std::string(settings::kTabBarVisible),
         .notes   = "Visibility of the document tab switcher bar",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kStatusBarVisible),
         .notes   = "Visibility of the status bar",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {true}}}},
        {.name    = std::string(settings::kHypertimeMapVisible),
         .notes   = "Visibility of the hypertime map",
         .schemas = {{.expectedTypes = {"bool"}, .defaultValues = {false}}}},
        {.name    = std::string(settings::kNotificationPosition),
         .notes   = "Screen position for toast notifications",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"top-right"}}}}},
        {.name    = std::string(settings::kNotificationDurationMs),
         .notes   = "Toast notification duration in milliseconds",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{3000}}}}},
        {.name    = std::string(settings::kRadialMenuRadius),
         .notes   = "Outer radius of radial context menu in pixels",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {130.0}}}},
        {.name    = std::string(settings::kRadialMenuInnerRadius),
         .notes   = "Inner deadzone radius of radial menu in pixels",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {42.0}}}},
        {.name    = std::string(settings::kLinkPanelFont),
         .notes   = "Typography role name (caption, label, body, title, mono); "
                    "empty follows label; legacy font descriptions are accepted",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {panel.font}}}},
        {.name    = std::string(settings::kLinkPanelMaxLines),
         .notes   = "Maximum wrapped lines per link-panel description",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{panel.maxLines}}}}},
        {.name    = std::string(settings::kLinkPanelMaxWidthShare),
         .notes   = "Maximum share of safe width occupied by the link panel",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{panel.maxWidthShare}}}}},
        {.name    = std::string(settings::kLinkPanelMaxHeightShare),
         .notes   = "Maximum share of safe height occupied by the link panel",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{panel.maxHeightShare}}}}},
        {.name    = std::string(settings::kLinkPanelMarginPx),
         .notes   = "Gap between the link panel and the window edge in pixels",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{panel.marginPx}}}}},
        {.name = "linkPanel.dockMaxHeightShare",
         .notes =
             "Maximum share of reading space used by the link inspector dock",
         .schemas = {{.expectedTypes = {"float"}, .defaultValues = {0.65}}}},
        {.name    = std::string(settings::kLinkPanelTopPx),
         .notes   = "Gap between the link panel and the window top in pixels",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{panel.topPx}}}}},
        {.name    = std::string(settings::kLinkPanelPaddingPx),
         .notes   = "Space inside the link panel's border in pixels",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{panel.paddingPx}}}}},
        {.name    = std::string(settings::kLinkPanelLineGapPx),
         .notes   = "Space between the link panel's lines in pixels",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{panel.lineGapPx}}}}},
        {.name    = std::string(settings::kLinkPanelBackgroundColour),
         .notes   = "Link panel background RGBA hexadecimal colour",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{
                          panel.backgroundColour}}}}},
        {.name    = std::string(settings::kLinkPanelTextColour),
         .notes   = "Link panel text RGBA hexadecimal colour",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{panel.textColour}}}}},
        {.name    = std::string(settings::kLinkPanelMutedColour),
         .notes   = "Link panel colour for unset and out-of-view entries",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{panel.mutedColour}}}}},
        {.name    = std::string(settings::kLinkPanelButtonColour),
         .notes   = "Link panel button RGBA hexadecimal colour",
         .schemas = {{.expectedTypes = {"integer"},
                      .defaultValues = {std::int64_t{panel.buttonColour}}}}},
        {.name    = std::string(settings::kLinkPanelChosenEdgeWidthPx),
         .notes   = "Same-hue edge width of the active occurrence in pixels",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{panel.chosenEdgeWidthPx}}}}},
        {.name    = std::string(settings::kLinkPanelMemberEdgeWidthPx),
         .notes   = "Same-hue edge width of secondary occurrences in pixels",
         .schemas = {{.expectedTypes = {"float"},
                      .defaultValues = {double{panel.memberEdgeWidthPx}}}}},
    };
    for (std::size_t i = 0; i < gleditor::ui::kFontRoleCount; ++i) {
      const auto role  = static_cast<gleditor::ui::FontRole>(i);
      const auto &font = modals.uiTheme.font(role);
      specs.push_back({.name    = settings::uiFontFamilyKey(role),
                       .notes   = "Nonempty typography font family and style",
                       .schemas = {{.expectedTypes = {"string"},
                                    .defaultValues = {font.family}}}});
      specs.push_back(lengthSpec(
          settings::uiFontPointsKey(role),
          "Positive finite typography font size in points", font.points));
    }
    break;
  }

  case SystemDocKind::Keymap:
    specs = {
        {.name    = std::string(settings::kModalGlobalCommands),
         .notes   = "Global commands allowed by modal scopes, one command per "
                    "d.args cell. An empty d.args rank disables global commands "
                    "while a modal is open.",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{}}}},
         .args    = {"std:xuzz/quit"}},
        // Xuzz Core Actions
        {.name    = std::string(settings::kKeymapQuit),
         .notes   = "Shortcut to save and close the application",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Q"}}}}},
        {.name    = std::string(settings::kKeymapSave),
         .notes   = "Shortcut to save or preserve active document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+S"}}}}},
        {.name    = std::string(settings::kKeymapClose),
         .notes   = "Shortcut to close the active document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+W"}}}}},
        {.name    = std::string(settings::kKeymapNextDoc),
         .notes   = "Shortcut to switch to next document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Tab"}}}}},
        {.name    = std::string(settings::kKeymapPrevDoc),
         .notes   = "Shortcut to switch to previous document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+Tab"}}}}},
        {.name    = std::string(settings::kKeymapDoc1),
         .notes   = "Shortcut to switch to document 1",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+1"}}}}},
        {.name    = std::string(settings::kKeymapDoc2),
         .notes   = "Shortcut to switch to document 2",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+2"}}}}},
        {.name    = std::string(settings::kKeymapDoc3),
         .notes   = "Shortcut to switch to document 3",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+3"}}}}},
        {.name    = std::string(settings::kKeymapDoc4),
         .notes   = "Shortcut to switch to document 4",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+4"}}}}},
        {.name    = std::string(settings::kKeymapDoc5),
         .notes   = "Shortcut to switch to document 5",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+5"}}}}},
        {.name    = std::string(settings::kKeymapDoc6),
         .notes   = "Shortcut to switch to document 6",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+6"}}}}},
        {.name    = std::string(settings::kKeymapDoc7),
         .notes   = "Shortcut to switch to document 7",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+7"}}}}},
        {.name    = std::string(settings::kKeymapDoc8),
         .notes   = "Shortcut to switch to document 8",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+8"}}}}},
        {.name    = std::string(settings::kKeymapDoc9),
         .notes   = "Shortcut to switch to document 9",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+9"}}}}},
        {.name    = std::string(settings::kKeymapBack),
         .notes   = "Shortcut to navigate to previous hypertime state",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+B"}}}}},
        {.name    = std::string(settings::kKeymapNewDoc),
         .notes   = "Shortcut to create a new document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+N"}}}}},
        {.name    = std::string(settings::kKeymapForward),
         .notes   = "Shortcut to branch/step forward in hypertime",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+N"}}}}},
        {.name    = std::string(settings::kKeymapOpenDoc),
         .notes   = "Shortcut to open a document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+O"}}}}},
        {.name    = std::string(settings::kKeymapOnionSkin),
         .notes   = "Shortcut to toggle 3D onion skinning",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+O"}}}}},
        {.name    = std::string(settings::kKeymapPouchToggle),
         .notes   = "Shortcut to toggle screen-edge pouch drawer",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+\\"}}}}},
        {.name    = std::string(settings::kKeymapPouchToggleF2),
         .notes   = "Function key to toggle screen-edge pouch drawer",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F2"}}}}},
        {.name    = std::string(settings::kKeymapTelescopeToggle),
         .notes   = "Shortcut to toggle swarm telescope overlay",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+T"}}}}},
        {.name    = std::string(settings::kKeymapTelescopeToggleF3),
         .notes   = "Function key to toggle swarm telescope overlay",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F3"}}}}},
        {.name    = std::string(settings::kKeymapEvidenceCase),
         .notes   = "Shortcut to open the private evidence case panel",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+Shift+E"}}}}},
        {.name    = std::string(settings::kKeymapPublicationDiscovery),
         .notes   = "Browse signed publications by author key or topic",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+D"}}}}},
        {.name  = std::string(settings::kKeymapLinkPackagePublish),
         .notes = "Prepare an independent signed package from published links",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+Shift+P"}}}}},
        {.name  = std::string(settings::kKeymapLinksResponses),
         .notes = "Discover and review packages referencing published scrolls",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+Shift+L"}}}}},
        {.name    = std::string(settings::kKeymapPublicationUpdates),
         .notes   = "Review verified publication updates and notification "
                    "subscriptions",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+U"}}}}},
        {.name    = std::string(settings::kKeymapTensionPhysicsToggle),
         .notes   = "Function key to toggle 3-way tension spring layout",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F4"}}}}},
        {.name    = std::string(settings::kKeymapUnlockTranscopyrightF5),
         .notes   = "Function key to unlock transcopyright span",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F5"}}}}},
        {.name    = std::string(settings::kKeymapUnlockTranscopyrightCtrlU),
         .notes   = "Shortcut to unlock transcopyright span (alternate)",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+U"}}}}},
        {.name    = std::string(settings::kKeymapScrubForward),
         .notes   = "Shortcut to scrub hypertime forward",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+]"}}}}},
        {.name    = std::string(settings::kKeymapScrubBackward),
         .notes   = "Shortcut to scrub hypertime backward",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+["}}}}},
        {.name    = std::string(settings::kKeymapTransclude),
         .notes   = "Shortcut to transclude selection into document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+T"}}}}},
        {.name    = std::string(settings::kKeymapXanalink),
         .notes   = "Shortcut to forge a xanalink",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+L"}}}}},
        {.name    = std::string(settings::kKeymapLinkNext),
         .notes   = "Select the next link on screen",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+N"}}}}},
        {.name    = std::string(settings::kKeymapLinkPrevious),
         .notes   = "Select the previous link on screen",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+P"}}}}},
        {.name    = std::string(settings::kKeymapLinkMemberNext),
         .notes   = "Choose the next member on the active side",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+J"}}}}},
        {.name    = std::string(settings::kKeymapLinkMemberPrevious),
         .notes   = "Choose the previous member on the active side",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+K"}}}}},
        {.name    = std::string(settings::kKeymapLinkOccurrenceNext),
         .notes   = "Choose the next place the chosen member appears",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+L"}}}}},
        {.name    = std::string(settings::kKeymapLinkOccurrencePrevious),
         .notes   = "Choose the previous place the chosen member appears",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+H"}}}}},
        {.name    = std::string(settings::kKeymapLinkCross),
         .notes   = "Make the other side of the selected link active",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+X"}}}}},
        {.name    = "std:xuzz/link_cancel_entry",
         .notes   = "Cancel pending endpoint entry without dismissing the link",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+Escape"}}}}},
        {.name    = std::string(settings::kKeymapLinkEnter),
         .notes   = "Go to the chosen place of the selected link",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+Return"}}}}},
        {.name    = std::string(settings::kKeymapLinkOrigin),
         .notes   = "Return to where the selected link was selected",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+O"}}}}},
        {.name    = "std:xuzz/link_controls_previous",
         .notes   = "Previous controls page without changing the link endpoint",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+PageUp"}}}}},
        {.name    = "std:xuzz/link_controls_next",
         .notes   = "Next controls page without changing the link endpoint",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+PageDown"}}}}},
        {.name    = "std:xuzz/link_controls",
         .notes   = "Toggle between reading and docked link controls without "
                    "changing the link",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+I"}}}}},
        {.name    = std::string(settings::kKeymapLinkDismiss),
         .notes   = "Put the selected link away",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+D"}}}}},
        {.name    = std::string(settings::kKeymapActivityBack),
         .notes   = "Return to the previous visit, not the previous version",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+B"}}}}},
        {.name    = std::string(settings::kKeymapActivityForward),
         .notes   = "Choose a saved forward visit",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+Y"}}}}},
        {.name = std::string(settings::kKeymapWalks),
         .notes =
             "Preview, restore, reference and annotate saved activity walks",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+W"}}}}},
        {.name    = std::string(settings::kKeymapLinkAddCell),
         .notes   = "Add the focused cell content to the pending xanalink",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+A"}}}}},
        {.name    = std::string(settings::kKeymapLinkFinish),
         .notes   = "Finish the document-to-cell xanalink",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+F"}}}}},
        {.name    = std::string(settings::kKeymapTranscludeCellToDoc),
         .notes   = "Transclude focused cell content at the document caret",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+T"}}}}},
        {.name    = std::string(settings::kKeymapTranscludeCellToCell),
         .notes   = "Transclude that content into a new connected cell",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+T"}}}}},
        {.name    = std::string(settings::kKeymapInsertExternRef),
         .notes   = "Choose a cell in another loaded slice and reference it",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+R"}}}}},
        {.name    = std::string(settings::kKeymapFocusToggle),
         .notes   = "Shortcut to move the keyboard between the document and "
                    "ZigZag",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F6"}}}}},
        {.name    = std::string(settings::kKeymapViewXanadocs),
         .notes   = "Show only xanadocs in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+1"}}}}},
        {.name    = std::string(settings::kKeymapViewSlices),
         .notes   = "Show only slices in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+2"}}}}},
        {.name    = std::string(settings::kKeymapViewBoth),
         .notes   = "Show xanadocs and slices together in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+3"}}}}},
        {.name    = std::string(settings::kKeymapCaretLeft),
         .notes   = "Move the caret one character left",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Left"}}}}},
        {.name    = std::string(settings::kKeymapCaretRight),
         .notes   = "Move the caret one character right",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Right"}}}}},
        {.name    = std::string(settings::kKeymapCaretUp),
         .notes   = "Move the caret up a line",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Up"}}}}},
        {.name    = std::string(settings::kKeymapCaretDown),
         .notes   = "Move the caret down a line",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Down"}}}}},
        {.name    = std::string(settings::kKeymapCaretWordLeft),
         .notes   = "Move the caret to the previous word",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Left"}}}}},
        {.name    = std::string(settings::kKeymapCaretWordRight),
         .notes   = "Move the caret to the next word",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Right"}}}}},
        {.name    = std::string(settings::kKeymapCaretLineStart),
         .notes   = "Move the caret to the start of the line",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Home"}}}}},
        {.name    = std::string(settings::kKeymapCaretLineEnd),
         .notes   = "Move the caret to the end of the line",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"End"}}}}},
        {.name    = std::string(settings::kKeymapCaretDocStart),
         .notes   = "Move the caret to the start of the document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Home"}}}}},
        {.name    = std::string(settings::kKeymapCaretDocEnd),
         .notes   = "Move the caret to the end of the document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+End"}}}}},
        {.name    = std::string(settings::kKeymapSelectLeft),
         .notes   = "Extend the selection one character left",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+Left"}}}}},
        {.name    = std::string(settings::kKeymapSelectRight),
         .notes   = "Extend the selection one character right",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+Right"}}}}},
        {.name    = std::string(settings::kKeymapSelectUp),
         .notes   = "Extend the selection up a line",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+Up"}}}}},
        {.name    = std::string(settings::kKeymapSelectDown),
         .notes   = "Extend the selection down a line",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+Down"}}}}},
        {.name    = std::string(settings::kKeymapSelectWordLeft),
         .notes   = "Extend the selection to the previous word",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+Left"}}}}},
        {.name    = std::string(settings::kKeymapSelectWordRight),
         .notes   = "Extend the selection to the next word",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+Right"}}}}},
        {.name    = std::string(settings::kKeymapSelectLineStart),
         .notes   = "Extend the selection to the start of the line",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+Home"}}}}},
        {.name    = std::string(settings::kKeymapSelectLineEnd),
         .notes   = "Extend the selection to the end of the line",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+End"}}}}},
        {.name    = std::string(settings::kKeymapNewline),
         .notes   = "Start a new line at the caret",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Return"}}}}},
        {.name    = std::string(settings::kKeymapDeleteForward),
         .notes   = "Delete the selection or the character after the caret",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Delete"}}}}},
        {.name    = std::string(settings::kKeymapNewSlice),
         .notes   = "Shortcut to start a new ZigZag slice in a new store",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+N"}}}}},
        {.name    = std::string(settings::kKeymapNewSliceInStore),
         .notes   = "Add a ZigZag slice to the current document's store",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+Shift+N"}}}}},
        {.name    = std::string(settings::kKeymapPouchDrop),
         .notes   = "Drop the selection into the notes pouch",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+D"}}}}},
        {.name    = std::string(settings::kKeymapPouchDropToLinkLeft),
         .notes   = "Drop the selection into the to-link-left pouch",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+1"}}}}},
        {.name    = std::string(settings::kKeymapPouchDropToLinkRight),
         .notes   = "Drop the selection into the to-link-right pouch",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+2"}}}}},
        {.name    = std::string(settings::kKeymapPouchDropNotes),
         .notes   = "Drop the selection into the notes pouch",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+3"}}}}},
        {.name    = std::string(settings::kKeymapPouchDropScratch),
         .notes   = "Drop the selection into the scratch pouch",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+4"}}}}},
        {.name    = std::string(settings::kKeymapPouchDropLeft),
         .notes   = "Drop the selection onto the clasp homestead bench",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+["}}}}},
        {.name    = std::string(settings::kKeymapPouchDropRight),
         .notes   = "Drop the selection onto the clasp toward bench",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+]"}}}}},
        {.name    = std::string(settings::kKeymapForgeClasp),
         .notes   = "Forge a link from the clasp benches",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+L"}}}}},
        {.name    = std::string(settings::kKeymapEditCell),
         .notes   = "Key to edit the focused cell text",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"E"}}}}},
        {.name    = std::string(settings::kKeymapMarkCell),
         .notes   = "Key to mark the focused cell as the far end of a link",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"M"}}}}},
        {.name    = std::string(settings::kKeymapLinkMarkedXPos),
         .notes   = "Key to link the focused cell to the marked one along X",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"L"}}}}},
        {.name  = std::string(settings::kKeymapLinkMarkedXNeg),
         .notes = "Key to link the marked cell before the focused one along X",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+L"}}}}},
        {.name    = std::string(settings::kKeymapOverviewToggle),
         .notes   = "Show or hide the overview of every open page",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+V"}}}}},
        {.name    = std::string(settings::kKeymapCancelQuotation),
         .notes   = "Cancel a quotation pickup or pending drop",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Escape"}}}}},
        {.name    = std::string(settings::kKeymapCancelLink),
         .notes   = "Shortcut to cancel pending xanalink mark",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+L"}}}}},
        {.name    = std::string(settings::kKeymapBeams),
         .notes   = "Shortcut to toggle links and transclusions beams",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+K"}}}}},
        {.name    = std::string(settings::kKeymapSworph),
         .notes   = "Shortcut to sworph between documents",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+K"}}}}},
        {.name    = std::string(settings::kKeymapPublish),
         .notes   = "Shortcut to publish sovereign document",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+S"}}}}},
        {.name = std::string(settings::kKeymapPublicationStatus),
         .notes =
             "Review publication completion and retry a pending publication",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+P"}}}}},
        {.name    = std::string(settings::kKeymapHistory),
         .notes   = "Shortcut to open history view",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+P"}}}}},
        {.name    = std::string(settings::kKeymapDelete),
         .notes   = "Shortcut to delete selected text or item",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Backspace"}}}}},
        {.name    = std::string(settings::kKeymapPageBreak),
         .notes   = "Shortcut to insert manual page break",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Return"}}}}},
        {.name    = std::string(settings::kKeymapHypertimeMap),
         .notes   = "Shortcut to toggle hypertime map",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+H"}}}}},
        {.name    = std::string(settings::kKeymapRadialMenu),
         .notes   = "Shortcut to invoke radial menu",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+M"}}}}},
        {.name    = std::string(settings::kKeymapQuotationToggle),
         .notes   = "Shortcut to toggle quotation builder overlay",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+Q"}}}}},
        {.name    = std::string(settings::kKeymapQuotationToggleF9),
         .notes   = "Shortcut to toggle quotation builder overlay (F9)",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F9"}}}}},

        // Branch Convergence Assistant Actions
        {.name    = std::string(settings::kKeymapConvergenceToggle),
         .notes   = "Shortcut to toggle branch convergence assistant banner",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+F6"}}}}},
        {.name    = std::string(settings::kKeymapConvergenceAdoptSpan),
         .notes   = "Shortcut to adopt selected span in branch convergence",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+A"}}}}},
        {.name    = std::string(settings::kKeymapConvergenceRetainEditions),
         .notes   = "Shortcut to retain both branches as named editions",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+E"}}}}},
        {.name  = std::string(settings::kKeymapConvergenceSynthesizeEdition),
         .notes = "Shortcut to synthesize new edition from convergent branches",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+Y"}}}}},

        // Zigzag Visualizer & Pure Vortex Actions
        {.name    = std::string(settings::kKeymapViewModeContent1),
         .notes   = "Shortcut to switch to Cell Content View",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"1"}}}}},
        {.name    = std::string(settings::kKeymapViewModeContentV),
         .notes   = "Shortcut to switch to Cell Content View (v)",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"V"}}}}},
        {.name    = std::string(settings::kKeymapViewModeTopology),
         .notes   = "Shortcut to switch to Topology View",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"2"}}}}},
        {.name    = std::string(settings::kKeymapViewModeTopologyT),
         .notes   = "Shortcut to switch to Topology View (t)",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"T"}}}}},
        {.name    = std::string(settings::kKeymapBundleExecution),
         .notes   = "Shortcut to switch to Execution dimension bundle",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+1"}}}}},
        {.name    = std::string(settings::kKeymapBundleScope),
         .notes   = "Shortcut to switch to Scope dimension bundle",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+2"}}}}},
        {.name    = std::string(settings::kKeymapBundleContract),
         .notes   = "Shortcut to switch to Contract dimension bundle",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+3"}}}}},
        {.name    = std::string(settings::kKeymapBundleLogic),
         .notes   = "Shortcut to switch to Logic dimension bundle",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+4"}}}}},
        {.name    = std::string(settings::kKeymapBundleStdlib),
         .notes   = "Shortcut to switch to Stdlib dimension bundle",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+5"}}}}},
        {.name    = std::string(settings::kKeymapBundleCycle),
         .notes   = "Shortcut to cycle active dimension bundle forward",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+B"}}}}},
        {.name    = std::string(settings::kKeymapTogglePalette),
         .notes   = "Shortcut to toggle Vortex opcode and library palette HUD",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F4"}}}}},
        {.name = std::string(settings::kKeymapVqlTranslateAttach),
         .notes =
             "Shortcut to translate VQL filter text and attach to active chain",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F5"}}}}},
        {.name    = std::string(settings::kKeymapToggleCommandBar),
         .notes   = "Shortcut to toggle interactive VQL Command Omnibar",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"F2"}}}}},
        {.name    = std::string(settings::kKeymapOpenCommandBarSlash),
         .notes   = "Shortcut to open Command Omnibar with / prefix",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"/"}}}}},
        {.name    = std::string(settings::kKeymapOpenCommandBarColon),
         .notes   = "Shortcut to open Command Omnibar with : prefix",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{":"}}}}},
        {.name    = std::string(settings::kKeymapConfirmAction),
         .notes   = "Shortcut to execute Command Omnibar or clone selected "
                    "palette symbol",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Return"}}}}},
        {.name    = std::string(settings::kKeymapDismissOverlay),
         .notes   = "Shortcut to dismiss Command Omnibar or palette HUD",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Escape"}}}}},
        {.name    = std::string(settings::kKeymapStepXPos),
         .notes   = "Shortcut to step focus positive along X dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Right"}}}}},
        {.name    = std::string(settings::kKeymapStepXNeg),
         .notes   = "Shortcut to step focus negative along X dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Left"}}}}},
        {.name    = std::string(settings::kKeymapStepYPos),
         .notes   = "Shortcut to step focus positive along Y dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Up"}}}}},
        {.name    = std::string(settings::kKeymapStepYNeg),
         .notes   = "Shortcut to step focus negative along Y dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Down"}}}}},
        {.name    = std::string(settings::kKeymapStepZPos),
         .notes   = "Shortcut to step focus positive along Z dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"PageUp"}}}}},
        {.name    = std::string(settings::kKeymapStepZNeg),
         .notes   = "Shortcut to step focus negative along Z dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"PageDown"}}}}},
        {.name    = std::string(settings::kKeymapSwapXY),
         .notes   = "Shortcut to swap X and Y dimension bindings",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Space"}}}}},
        {.name    = std::string(settings::kKeymapCycleDimsForward),
         .notes   = "Shortcut to cycle active dimension bindings forward",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Tab"}}}}},
        {.name    = std::string(settings::kKeymapCycleDimsBackward),
         .notes   = "Shortcut to cycle active dimension bindings backward",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+Tab"}}}}},
        {.name    = std::string(settings::kKeymapJumpHome),
         .notes   = "Shortcut to jump focus to home cell",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Home"}}}}},
        {.name    = std::string(settings::kKeymapHopHead),
         .notes   = "Shortcut to hop to head of current rank along X dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Home"}}}}},
        {.name    = std::string(settings::kKeymapHopTail),
         .notes   = "Shortcut to hop to tail of current rank along X dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+End"}}}}},
        {.name    = std::string(settings::kKeymapDuplicateFocusCell),
         .notes   = "Shortcut to duplicate focused cell along d.clone",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+C"}}}}},
        {.name    = std::string(settings::kKeymapRasterizePrint),
         .notes   = "Shortcut to print 2D raster reading text to stdout",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"R"}}}}},
        {.name    = std::string(settings::kKeymapExportLinkPackage),
         .notes   = "Shortcut to export current slice as Xanadu LinkPackage",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+E"}}}}},
        {.name = std::string(settings::kKeymapInsertCellXPos),
         .notes =
             "Shortcut to insert connected cell positive along X dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"N"}}}}},
        {.name = std::string(settings::kKeymapInsertCellXNeg),
         .notes =
             "Shortcut to insert connected cell negative along X dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+N"}}}}},
        {.name = std::string(settings::kKeymapInsertCellYPos),
         .notes =
             "Shortcut to insert connected cell positive along Y dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"D"}}}}},
        {.name = std::string(settings::kKeymapInsertCellYNeg),
         .notes =
             "Shortcut to insert connected cell negative along Y dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+D"}}}}},
        {.name  = std::string(settings::kKeymapUnlinkXPos),
         .notes = "Shortcut to unlink focused cell along positive X dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"U"}}}}},
        {.name  = std::string(settings::kKeymapUnlinkXNeg),
         .notes = "Shortcut to unlink focused cell along negative X dimension",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+U"}}}}},
        {.name    = std::string(settings::kKeymapDeleteFocusCell),
         .notes   = "Shortcut to delete currently focused cell",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Delete"}}}}},
        {.name    = std::string(settings::kKeymapDeleteFocusCellBksp),
         .notes   = "Shortcut to delete currently focused cell (backspace)",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Backspace"}}}}},
        {.name    = std::string(settings::kKeymapSaveStore),
         .notes   = "Shortcut to save current slice to sovereign store",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Shift+S"}}}}},
        {.name    = std::string(settings::kKeymapLensOpen),
         .notes   = "Mount the focused file cell's delegate lens",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"O"}}}}},
        {.name    = std::string(settings::kKeymapLensBack),
         .notes   = "Unmount the delegate lens at or above the focus",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"B"}}}}},
        {.name    = std::string(settings::kKeymapLensNextPage),
         .notes   = "Materialize the lens's next deferred page",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"P"}}}}},
        {.name    = std::string(settings::kKeymapLensCommit),
         .notes   = "Commit the lens's dirty edits to its source",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+S"}}}}},
        {.name    = std::string(settings::kKeymapLensPromote),
         .notes   = "Promote the focused row or page to the annotation store",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+P"}}}}},
        {.name    = std::string(settings::kKeymapLensOpenSource),
         .notes   = "Pick a file or directory to open as a lens",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+O"}}}}},

        // Xuzz Zigzag Presentation Actions
        {.name    = std::string(settings::kKeymapZigzagTogglePalette),
         .notes   = "Shortcut to toggle presentation palette HUD in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+F4"}}}}},
        {.name    = std::string(settings::kKeymapZigzagVqlTranslateAttach),
         .notes   = "Shortcut to translate and attach VQL in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+F5"}}}}},
        {.name    = std::string(settings::kKeymapZigzagToggleCommandBar),
         .notes   = "Shortcut to toggle Command Omnibar in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Shift+F2"}}}}},
        {.name    = std::string(settings::kKeymapZigzagOpenCommandBarSlash),
         .notes   = "Shortcut to open Omnibar with / prefix in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+/"}}}}},
        {.name    = std::string(settings::kKeymapZigzagOpenCommandBarColon),
         .notes   = "Shortcut to open Omnibar with : prefix in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+:"}}}}},
        {.name    = std::string(settings::kKeymapZigzagViewModeContent),
         .notes   = "Shortcut to switch to Cell Content View in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+V"}}}}},
        {.name    = std::string(settings::kKeymapZigzagViewModeTopology),
         .notes   = "Shortcut to switch to Topology View in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+T"}}}}},
        {.name    = std::string(settings::kKeymapZigzagBundleExecution),
         .notes   = "Shortcut to switch to Execution bundle in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+1"}}}}},
        {.name    = std::string(settings::kKeymapZigzagBundleScope),
         .notes   = "Shortcut to switch to Scope bundle in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+2"}}}}},
        {.name    = std::string(settings::kKeymapZigzagBundleContract),
         .notes   = "Shortcut to switch to Contract bundle in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+3"}}}}},
        {.name    = std::string(settings::kKeymapZigzagBundleLogic),
         .notes   = "Shortcut to switch to Logic bundle in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+4"}}}}},
        {.name    = std::string(settings::kKeymapZigzagBundleStdlib),
         .notes   = "Shortcut to switch to Stdlib bundle in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+5"}}}}},
        {.name    = std::string(settings::kKeymapZigzagBundleCycle),
         .notes   = "Shortcut to cycle dimension bundles in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+B"}}}}},
        {.name    = std::string(settings::kKeymapZigzagSwapXY),
         .notes   = "Shortcut to swap X and Y axes in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+X"}}}}},
        {.name    = std::string(settings::kKeymapZigzagCycleDimsForward),
         .notes   = "Shortcut to cycle active dimensions forward in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+]"}}}}},
        {.name    = std::string(settings::kKeymapZigzagCycleDimsBackward),
         .notes   = "Shortcut to cycle active dimensions backward in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+["}}}}},
        {.name    = std::string(settings::kKeymapZigzagJumpHome),
         .notes   = "Shortcut to jump focus to home cell in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Home"}}}}},
        {.name    = std::string(settings::kKeymapZigzagHopHead),
         .notes   = "Shortcut to hop to rank head in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+Home"}}}}},
        {.name    = std::string(settings::kKeymapZigzagHopTail),
         .notes   = "Shortcut to hop to rank tail in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+End"}}}}},
        {.name    = std::string(settings::kKeymapZigzagDuplicateCell),
         .notes   = "Shortcut to duplicate focused cell in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Shift+C"}}}}},
        {.name    = std::string(settings::kKeymapZigzagSaveStore),
         .notes   = "Shortcut to save presentation store in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Ctrl+Alt+S"}}}}},
        {.name    = std::string(settings::kKeymapZigzagStepXPos),
         .notes   = "Shortcut to step positive along X dimension in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Right"}}}}},
        {.name    = std::string(settings::kKeymapZigzagStepXNeg),
         .notes   = "Shortcut to step negative along X dimension in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Left"}}}}},
        {.name    = std::string(settings::kKeymapZigzagStepYPos),
         .notes   = "Shortcut to step positive along Y dimension in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Up"}}}}},
        {.name    = std::string(settings::kKeymapZigzagStepYNeg),
         .notes   = "Shortcut to step negative along Y dimension in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+Down"}}}}},
        {.name    = std::string(settings::kKeymapZigzagStepZPos),
         .notes   = "Shortcut to step positive along Z dimension in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+PageUp"}}}}},
        {.name    = std::string(settings::kKeymapZigzagStepZNeg),
         .notes   = "Shortcut to step negative along Z dimension in Xuzz",
         .schemas = {{.expectedTypes = {"string"},
                      .defaultValues = {std::string{"Alt+PageDown"}}}}},
    };
    break;

  case SystemDocKind::Pouches:
    specs = {
        {.name    = std::string(settings::kPouchZoneToLinkLeft),
         .notes   = "Left transclusion staging drop zone: [label, auraColor, "
                    "heightWeight]",
         .schemas = {{.expectedTypes = {"string", "integer", "float"},
                      .defaultValues = {std::string{"To Link (Left)"},
                                        static_cast<std::int64_t>(0x06B6D4FFU),
                                        1.0}}}},
        {.name    = std::string(settings::kPouchZoneToLinkRight),
         .notes   = "Right transclusion staging drop zone: [label, auraColor, "
                    "heightWeight]",
         .schemas = {{.expectedTypes = {"string", "integer", "float"},
                      .defaultValues = {std::string{"To Link (Right)"},
                                        static_cast<std::int64_t>(0xEC4899FFU),
                                        1.0}}}},
        {.name    = std::string(settings::kPouchZoneNotes),
         .notes   = "Notes drop zone: [label, auraColor, heightWeight]",
         .schemas = {{.expectedTypes = {"string", "integer", "float"},
                      .defaultValues = {std::string{"Notes"},
                                        static_cast<std::int64_t>(0xEAB308FFU),
                                        1.0}}}},
        {.name    = std::string(settings::kPouchZoneScratch),
         .notes   = "Scratch drop zone: [label, auraColor, heightWeight]",
         .schemas = {{.expectedTypes = {"string", "integer", "float"},
                      .defaultValues = {std::string{"Scratch"},
                                        static_cast<std::int64_t>(0x10B981FFU),
                                        1.0}}}},
    };
    break;

  case SystemDocKind::Count:
    break;
  }
  return specs;
}

MicroversionId
initializeSystemStoreGenesis(Store &store, const SystemDocKind kind,
                             const std::optional<MicroversionId> parent) {
  auto cur      = resolveStartingVersion(store, parent);
  auto manifold = store.rebuildManifold(cur);
  if (!manifold.home()) {
    if (store.homeCell()) {
      throw std::invalid_argument(
          "system store parent predates genesis; a second home cell cannot "
          "be created on this branch");
    }
    cur      = store.sliceGenesis(cur);
    manifold = store.rebuildManifold(cur);
  }
  const auto home = manifold.home().value();

  // Mint all 9 dimensions (d.dims was minted by sliceGenesis)
  getOrMakeDim(store, cur, manifold, kDimVars);
  getOrMakeDim(store, cur, manifold, kDimValues);
  const auto groupsDim = getOrMakeDim(store, cur, manifold, kDimGroups);
  getOrMakeDim(store, cur, manifold, kDimSubgroups);
  getOrMakeDim(store, cur, manifold, kDimClone);
  const auto notesDim   = getOrMakeDim(store, cur, manifold, kDimNotes);
  const auto schemasDim = getOrMakeDim(store, cur, manifold, kDimSchemas);
  getOrMakeDim(store, cur, manifold, kDimAlternates);
  getOrMakeDim(store, cur, manifold, kDimDefault);
  getOrMakeDim(store, cur, manifold, kDimMin);
  getOrMakeDim(store, cur, manifold, kDimMax);
  getOrMakeDim(store, cur, manifold, kDimArgs);

  // Set home cell description of dimensions in use
  constexpr std::string_view kHomeDesc =
      "Dimensions in use:\n"
      "- d.dims: dimension registry (posward from home)\n"
      "- d.vars: master setting names (posward from home) and group member "
      "clones\n"
      "- d.values: active setting values (posward from setting name)\n"
      "- d.groups: top-level group rank (posward from home; 1st cell is blank "
      "empty group) and sibling groups\n"
      "- d.subgroups: hierarchical subgroup rank (posward from parent group)\n"
      "- d.clone: master setting to group clone, and prototype type cell to "
      "schema type clone\n"
      "- d.notes: store description (posward from home) and setting "
      "description (posward from setting)\n"
      "- d.schemas: schema shape blank cell (posward from setting), and "
      "expected type clones\n"
      "- d.alternates: alternative schema shape choices (posward between blank "
      "cells)\n"
      "- d.default: default value cell (posward from each schema type clone)\n"
      "- d.min, d.max: an integer type's inclusive bounds, one cell each "
      "(posward from the schema type clone)\n"
      "- d.args: cell arguments, one cell each (posward from the setting)";
  cur      = store.setCellText(cur, home, kHomeDesc);
  manifold = store.rebuildManifold(cur);

  // Mint store-level notes cell off home along +d.notes
  const auto storeNoteCell =
      manifold.linked(home, notesDim, zigzag::DimVector::POS);
  if (!storeNoteCell) {
    const std::string storeNoteText = "Sovereign system store managing " +
                                      std::string(systemDocName(kind)) +
                                      " configuration.";
    cur                = store.makeCell(cur, storeNoteText);
    const auto noteRef = store.cellRefOf(cur).value();
    manifold           = store.rebuildManifold(cur);
    cur = store.setLink(cur, home, notesDim, zigzag::DimVector::POS, noteRef);
    manifold = store.rebuildManifold(cur);
  }

  // Mint empty group (blank cell) off home along +d.groups if not present
  const auto firstGroupCell =
      manifold.linked(home, groupsDim, zigzag::DimVector::POS);
  if (!firstGroupCell) {
    cur                      = store.makeCell(cur, "");
    const auto emptyGroupRef = store.cellRefOf(cur).value();
    manifold                 = store.rebuildManifold(cur);
    cur      = store.setLink(cur, home, groupsDim, zigzag::DimVector::POS,
                             emptyGroupRef);
    manifold = store.rebuildManifold(cur);
  }

  // Mint prototype type cells along d.schemas off d.schemas dimension cell
  const auto protoHead =
      manifold.linked(schemasDim, schemasDim, zigzag::DimVector::POS);
  if (!protoHead) {
    const std::string_view protoTypes[] = {"float", "integer", "bool",
                                           "string"};
    auto prev                           = schemasDim;
    for (const auto &typeStr : protoTypes) {
      cur             = store.makeCell(cur, typeStr);
      const auto cell = store.cellRefOf(cur).value();
      manifold        = store.rebuildManifold(cur);
      cur = store.setLink(cur, prev, schemasDim, zigzag::DimVector::POS, cell);
      manifold = store.rebuildManifold(cur);
      prev     = cell;
    }
  }

  store.repointCurrentVersion(cur);
  return cur;
}

namespace {
/// A cell's value as settings read it: its typed bits when it carries them
/// (R6), its text otherwise. Never parses the text.
template <typename ManifoldT>
CellValue cellValueOf(const ManifoldT &manifold, const zigzag::CellRef cell,
                      const SpanReader &reader) {
  const auto asValue = [](const auto bits) { return CellValue{bits}; };
  const auto typed =
      manifold.asDouble(cell)
          .transform(asValue)
          .or_else([&] { return manifold.asInt64(cell).transform(asValue); })
          .or_else([&] { return manifold.asBool(cell).transform(asValue); });
  return typed ? *typed : CellValue{manifold.textOf(cell, reader)};
}

} // namespace

namespace {

/// How a setting's notes end for a bounded integer row: `; range: <min> to
/// <max>`. The part before it is the row's role and is left alone.
constexpr std::string_view kRangeNotesMarker = "; range: ";

std::string_view withoutRangeNotes(const std::string_view notes) {
  const auto at = notes.rfind(kRangeNotesMarker);
  return at == std::string_view::npos ? notes : notes.substr(0, at);
}

std::string_view rangeNotesOf(const std::string_view notes) {
  const auto at = notes.rfind(kRangeNotesMarker);
  return at == std::string_view::npos ? std::string_view{} : notes.substr(at);
}

struct BoundDims {
  zigzag::DimRef schemas, min, max, values, notes;
};

/// Writes @p spec's integer bounds, and the range text of its notes, onto the
/// existing setting @p master, and leaves its value alone. A stored value the
/// new range refuses is kept and named in a warning: the reader refuses it and
/// uses the default.
MicroversionId refreshBounds(Store &store, MicroversionId cur,
                             const zigzag::CellRef master,
                             const SettingSpec &spec, const BoundDims dims) {
  if (spec.schemas.empty() || spec.schemas.front().bounds.empty()) return cur;
  const auto &want   = spec.schemas.front().bounds;
  const auto &reader = static_cast<const SpanReader &>(store);
  const auto fold    = [&] { return store.rebuildManifold(cur); };
  auto folded        = fold();

  const auto blank = zigzag::step(folded, master, dims.schemas);
  if (!blank) return cur;
  const auto types = zigzag::rankAfter(folded, *blank, dims.schemas) |
                     std::ranges::to<std::vector>();
  for (std::size_t i = 0; i < types.size() && i < want.size(); ++i) {
    const auto put = [&](const std::optional<std::int64_t> bound,
                         const zigzag::DimRef dim) {
      if (!bound) return;
      folded = fold();
      if (const auto cell = zigzag::step(folded, types[i], dim)) {
        const auto have     = cellValueOf(folded, *cell, reader);
        const auto *const n = std::get_if<std::int64_t>(&have);
        if (n != nullptr && *n == *bound) return;
        cur = store.setScalar(cur, *cell, *bound);
        return;
      }
      zigzag::CellRef ref{zigzag::noCell};
      cur    = makeValueCell(store, cur, CellValue{*bound}, ref);
      folded = fold();
      cur    = store.setLink(cur, types[i], dim, zigzag::DimVector::POS, ref);
    };
    put(want[i].min, dims.min);
    put(want[i].max, dims.max);
  }

  folded = fold();
  if (const auto notesCell = zigzag::step(folded, master, dims.notes)) {
    const auto have   = folded.textOf(*notesCell, reader);
    const auto suffix = rangeNotesOf(spec.notes);
    if (!suffix.empty() && rangeNotesOf(have) != suffix) {
      cur = store.setCellText(cur, *notesCell,
                              std::string{withoutRangeNotes(have)} +
                                  std::string{suffix});
    }
  }

  folded = fold();
  if (const auto valueCell = zigzag::step(folded, master, dims.values)) {
    const auto stored   = cellValueOf(folded, *valueCell, reader);
    const auto *const n = std::get_if<std::int64_t>(&stored);
    if (n != nullptr && !want.empty() &&
        ((want.front().min && *n < *want.front().min) ||
         (want.front().max && *n > *want.front().max))) {
      GLEDITOR_LOG_WARN("xuzz.settings",
                        "{} is {}, outside its range; the value is kept and "
                        "the default applies until it is edited",
                        spec.name, *n);
    }
  }
  return cur;
}
} // namespace

MicroversionId ensureSetting(Store &store,
                             const std::optional<MicroversionId> parent,
                             const SettingSpec &spec) {
  auto cur = resolveStartingVersion(store, parent);

  std::optional<zigzag::Manifold> folded;
  if (const auto act = store.manifoldAt(cur)) {
    folded = **act;
  } else {
    folded = store.rebuildManifold(cur);
  }
  if (!folded->home()) {
    if (store.homeCell()) {
      throw std::invalid_argument(
          "system settings parent predates store genesis; a second home cell "
          "cannot be created on this branch");
    }
    cur    = initializeSystemStoreGenesis(store, SystemDocKind::Layout, cur);
    folded = store.rebuildManifold(cur);
  }
  zigzag::Manifold localM   = folded.value();
  const auto varsDim        = getOrMakeDim(store, cur, localM, kDimVars);
  const auto valuesDim      = getOrMakeDim(store, cur, localM, kDimValues);
  const auto groupsDim      = getOrMakeDim(store, cur, localM, kDimGroups);
  const auto subgroupsDim   = getOrMakeDim(store, cur, localM, kDimSubgroups);
  const auto cloneDim       = getOrMakeDim(store, cur, localM, kDimClone);
  const auto notesDim       = getOrMakeDim(store, cur, localM, kDimNotes);
  const auto schemasDim     = getOrMakeDim(store, cur, localM, kDimSchemas);
  const auto altsDim        = getOrMakeDim(store, cur, localM, kDimAlternates);
  const auto defaultDim     = getOrMakeDim(store, cur, localM, kDimDefault);
  const auto minDim         = getOrMakeDim(store, cur, localM, kDimMin);
  const auto maxDim         = getOrMakeDim(store, cur, localM, kDimMax);
  const auto argsDim        = getOrMakeDim(store, cur, localM, kDimArgs);
  folded                    = localM;
  const zigzag::Manifold *m = &folded.value();
  const auto &reader        = static_cast<const SpanReader &>(store);
  const auto home           = m->home();
  if (!home) {
    throw std::logic_error("system settings version has no home cell");
  }

  // A dotted name is its own identity: its master cell is on d.vars already.
  // An explicit path is checked in its group below, because the same leaf may
  // legitimately exist in another group.
  if (!spec.groupPath) {
    if (const auto master = cellNamed(zigzag::rankAfter(*m, *home, varsDim), *m,
                                      spec.name, reader)) {
      // The row exists and its value is the user's. Its bounds and their text
      // are the registry's, so they are written again from the spec: a store
      // from before ranges gets them, and a changed registry reaches a row
      // seeded earlier (design/projects/limits-as-settings.md §7.3).
      return refreshBounds(store, cur, *master, spec,
                           {schemasDim, minDim, maxDim, valuesDim, notesDim});
    }
  }
  const auto lastMasterVar = zigzag::rankTail(*m, *home, varsDim);

  // Parse group hierarchy tokens, or take the path as given.
  auto tokens = spec.groupPath ? *spec.groupPath : splitTokens(spec.name, '.');
  if (spec.groupPath) {
    tokens.push_back(spec.name);
  }
  const std::string masterName = spec.groupPath ? [&] {
    std::string joined;
    for (const auto &token : tokens) {
      joined += (joined.empty() ? "" : ".") + token;
    }
    return joined;
  }()
                                                : spec.name;
  const auto emptyGroupCell =
      m->linked(*home, groupsDim, zigzag::DimVector::POS);

  if (!emptyGroupCell) {
    throw std::runtime_error("system settings group rank is missing its head");
  }
  zigzag::CellRef targetGroupCell = *emptyGroupCell;
  if (tokens.size() > 1) {
    // Navigate or mint top group
    const auto &topGroupName = tokens[0];
    auto topGroup = cellNamed(zigzag::rankAfter(*m, *emptyGroupCell, groupsDim),
                              *m, topGroupName, reader);

    if (!topGroup) {
      const auto lastTopGroup =
          zigzag::rankTail(*m, *emptyGroupCell, groupsDim);
      cur                     = store.makeCell(cur, topGroupName);
      const auto topGroupCell = store.cellRefOf(cur).value();
      topGroup                = topGroupCell;
      folded                  = store.rebuildManifold(cur);
      m                       = &folded.value();
      cur = store.setLink(cur, lastTopGroup, groupsDim, zigzag::DimVector::POS,
                          topGroupCell);
      folded = store.rebuildManifold(cur);
      m      = &folded.value();
    }

    // Subgroups
    zigzag::CellRef currentGroup = *topGroup;
    for (std::size_t k = 1; k < tokens.size() - 1; ++k) {
      const auto &subName = tokens[k];
      const auto firstChild =
          m->linked(currentGroup, subgroupsDim, zigzag::DimVector::POS);
      const auto matched =
          firstChild ? cellNamed(zigzag::rank(*m, *firstChild, groupsDim), *m,
                                 subName, reader)
                     : std::optional<zigzag::CellRef>{};
      if (matched) {
        currentGroup = *matched;
      } else {
        const auto lastSub    = firstChild
                                    ? zigzag::rankTail(*m, *firstChild, groupsDim)
                                    : currentGroup;
        cur                   = store.makeCell(cur, subName);
        const auto matchedSub = store.cellRefOf(cur).value();
        folded                = store.rebuildManifold(cur);
        m                     = &folded.value();
        if (!firstChild) {
          cur = store.setLink(cur, currentGroup, subgroupsDim,
                              zigzag::DimVector::POS, matchedSub);
        } else {
          cur = store.setLink(cur, lastSub, groupsDim, zigzag::DimVector::POS,
                              matchedSub);
        }
        folded       = store.rebuildManifold(cur);
        m            = &folded.value();
        currentGroup = matchedSub;
      }
    }
    targetGroupCell = currentGroup;
  }

  if (spec.groupPath &&
      cellNamed(zigzag::rankAfter(*m, targetGroupCell, varsDim), *m,
                tokens.back(), reader)) {
    return cur;
  }

  // Mint master setting cell on d.vars from home
  cur                   = store.makeCell(cur, masterName);
  const auto masterCell = store.cellRefOf(cur).value();
  folded                = store.rebuildManifold(cur);
  m                     = &folded.value();
  cur    = store.setLink(cur, lastMasterVar, varsDim, zigzag::DimVector::POS,
                         masterCell);
  folded = store.rebuildManifold(cur);
  m      = &folded.value();

  // Mint setting clone on d.vars from targetGroupCell
  const auto lastGroupVar = zigzag::rankTail(*m, targetGroupCell, varsDim);

  const auto &leafName = tokens.back();
  cur                  = store.makeCell(cur, leafName);
  const auto cloneRef  = store.cellRefOf(cur).value();
  folded               = store.rebuildManifold(cur);
  m                    = &folded.value();
  cur    = store.setLink(cur, lastGroupVar, varsDim, zigzag::DimVector::POS,
                         cloneRef);
  folded = store.rebuildManifold(cur);
  m      = &folded.value();
  cur    = store.setLink(cur, masterCell, cloneDim, zigzag::DimVector::POS,
                         cloneRef);
  folded = store.rebuildManifold(cur);
  m      = &folded.value();

  // Notes
  if (!spec.notes.empty()) {
    cur                = store.makeCell(cur, spec.notes);
    const auto noteRef = store.cellRefOf(cur).value();
    folded             = store.rebuildManifold(cur);
    m                  = &folded.value();
    cur    = store.setLink(cur, masterCell, notesDim, zigzag::DimVector::POS,
                           noteRef);
    folded = store.rebuildManifold(cur);
    m      = &folded.value();
  }

  // Cell arguments: one cell each along d.args from the master.
  auto prevArg = masterCell;
  for (const auto &arg : spec.args) {
    cur                = store.makeCell(cur, arg);
    const auto argCell = store.cellRefOf(cur).value();
    cur = store.setLink(cur, prevArg, argsDim, zigzag::DimVector::POS, argCell);
    folded  = store.rebuildManifold(cur);
    m       = &folded.value();
    prevArg = argCell;
  }

  // Schemas and defaults
  auto schemasToBuild = spec.schemas;
  if (schemasToBuild.empty()) {
    auto &shape = schemasToBuild.emplace_back();
    shape.expectedTypes.emplace_back("string");
    shape.defaultValues.emplace_back(std::string{});
  }

  std::optional<zigzag::CellRef> prevBlank;
  for (std::size_t s = 0; s < schemasToBuild.size(); ++s) {
    const auto &shape   = schemasToBuild[s];
    cur                 = store.makeCell(cur, "");
    const auto blankRef = store.cellRefOf(cur).value();
    folded              = store.rebuildManifold(cur);
    m                   = &folded.value();

    if (!prevBlank) {
      cur = store.setLink(cur, masterCell, schemasDim, zigzag::DimVector::POS,
                          blankRef);
    } else {
      cur = store.setLink(cur, *prevBlank, altsDim, zigzag::DimVector::POS,
                          blankRef);
    }
    folded    = store.rebuildManifold(cur);
    m         = &folded.value();
    prevBlank = blankRef;

    auto prevTypeClone = blankRef;
    for (std::size_t i = 0; i < shape.expectedTypes.size(); ++i) {
      const auto &typeName = shape.expectedTypes[i];
      cur                  = store.makeCell(cur, typeName);
      const auto typeRef   = store.cellRefOf(cur).value();
      folded               = store.rebuildManifold(cur);
      m                    = &folded.value();

      cur           = store.setLink(cur, prevTypeClone, schemasDim,
                                    zigzag::DimVector::POS, typeRef);
      folded        = store.rebuildManifold(cur);
      m             = &folded.value();
      prevTypeClone = typeRef;

      // Link to prototype type cell on d.clone
      if (const auto protoCell =
              findPrototypeCell(*m, schemasDim, typeName, reader)) {
        cur = store.setLink(cur, *protoCell, cloneDim, zigzag::DimVector::POS,
                            typeRef);
        folded = store.rebuildManifold(cur);
        m      = &folded.value();
      }

      // Default value
      if (i < shape.defaultValues.size()) {
        zigzag::CellRef defValRef{zigzag::noCell};
        cur    = makeValueCell(store, cur, shape.defaultValues[i], defValRef);
        folded = store.rebuildManifold(cur);
        m      = &folded.value();
        cur    = store.setLink(cur, typeRef, defaultDim, zigzag::DimVector::POS,
                               defValRef);
        folded = store.rebuildManifold(cur);
        m      = &folded.value();
      }

      // Integer bounds, each a scalar cell on its own dimension.
      if (i < shape.bounds.size()) {
        const auto putBound = [&](const std::optional<std::int64_t> bound,
                                  const zigzag::DimRef dim) {
          if (!bound) return;
          zigzag::CellRef boundRef{zigzag::noCell};
          cur    = makeValueCell(store, cur, CellValue{*bound}, boundRef);
          folded = store.rebuildManifold(cur);
          m      = &folded.value();
          cur    = store.setLink(cur, typeRef, dim, zigzag::DimVector::POS,
                                 boundRef);
          folded = store.rebuildManifold(cur);
          m      = &folded.value();
        };
        putBound(shape.bounds[i].min, minDim);
        putBound(shape.bounds[i].max, maxDim);
      }
    }
  }

  // Active values along d.values from master
  const auto &initialDefaults = schemasToBuild[0].defaultValues;
  auto prevVal                = masterCell;
  for (const auto &val : initialDefaults) {
    zigzag::CellRef valRef{zigzag::noCell};
    cur    = makeValueCell(store, cur, val, valRef);
    folded = store.rebuildManifold(cur);
    m      = &folded.value();
    cur =
        store.setLink(cur, prevVal, valuesDim, zigzag::DimVector::POS, valRef);
    folded  = store.rebuildManifold(cur);
    m       = &folded.value();
    prevVal = valRef;
  }

  return cur;
}

MicroversionId ensureAllSettings(Store &store,
                                 const std::optional<MicroversionId> parent,
                                 const SystemDocKind kind) {
  auto cur = resolveStartingVersion(store, parent);
  if (!store.rebuildManifold(cur).home()) {
    cur = initializeSystemStoreGenesis(store, kind, cur);
  }
  for (const auto &spec : defaultSettingSpecs(kind)) {
    cur = ensureSetting(store, cur, spec);
  }
  store.repointCurrentVersion(cur);
  return cur;
}

MicroversionId ensureAllSettings(Store &store, const SystemDocKind kind) {
  return ensureAllSettings(store, std::nullopt, kind);
}

void initializeSystemStore(Store &store, const SystemDocKind kind) {
  const std::string p1 = defaultSystemDocSchema(kind);
  const std::string p2 = defaultSystemDocNotes(kind);

  MicroversionId cur{};
  cur = store.makeXanadoc(cur, systemDocName(kind));
  cur = store.insert(cur, 0, p1);

  const auto p1Size = static_cast<std::uint32_t>(p1.size());
  cur               = store.insertBreak(cur, p1Size);
  cur               = store.insert(cur, p1Size, p2);

  const Version doc = store.rebuild(cur);

  // Format links for Page 1 header
  constexpr std::string_view schemaHeader = "Schema and Purpose";
  const auto schemaHeaderSpans =
      doc.spansFor(0, static_cast<std::uint32_t>(schemaHeader.size()));
  if (!schemaHeaderSpans.empty()) {
    Link boldLink;
    boldLink.type  = LinkType::Format;
    boldLink.tier  = ProminenceTier::Author;
    boldLink.owner = "system";
    boldLink.left  = schemaHeaderSpans;
    boldLink.right = {vocabularySpanFor(FormatAttribute::Bold)};
    cur            = store.addLink(cur, std::move(boldLink));

    Link centreLink;
    centreLink.type  = LinkType::Format;
    centreLink.tier  = ProminenceTier::Author;
    centreLink.owner = "system";
    centreLink.left  = schemaHeaderSpans;
    centreLink.right = {vocabularySpanFor(FormatAttribute::AlignCentre)};
    cur              = store.addLink(cur, std::move(centreLink));
  }

  // Format links for Page 2 header
  constexpr std::string_view notesHeader = "Notes";
  const auto notesHeaderSpans =
      doc.spansFor(p1Size, static_cast<std::uint32_t>(notesHeader.size()));
  if (!notesHeaderSpans.empty()) {
    Link boldLink;
    boldLink.type  = LinkType::Format;
    boldLink.tier  = ProminenceTier::Author;
    boldLink.owner = "system";
    boldLink.left  = notesHeaderSpans;
    boldLink.right = {vocabularySpanFor(FormatAttribute::Bold)};
    cur            = store.addLink(cur, std::move(boldLink));

    Link centreLink;
    centreLink.type  = LinkType::Format;
    centreLink.tier  = ProminenceTier::Author;
    centreLink.owner = "system";
    centreLink.left  = notesHeaderSpans;
    centreLink.right = {vocabularySpanFor(FormatAttribute::AlignCentre)};
    cur              = store.addLink(cur, std::move(centreLink));
  }

  // Bidirectional xanalink between the schema and notes pages, per this
  // repo's system-xanadoc governance: every system xanadoc is xanalinked to
  // both its schema/purpose page and its notes page.
  const auto p1Spans = doc.spansFor(0, p1Size);
  const auto p2Spans =
      doc.spansFor(p1Size, static_cast<std::uint32_t>(p2.size()));

  if (!p1Spans.empty() && !p2Spans.empty()) {
    Link schemaNotesLink;
    schemaNotesLink.type  = LinkType::Comment;
    schemaNotesLink.tier  = ProminenceTier::Author;
    schemaNotesLink.owner = "system";
    schemaNotesLink.left  = p1Spans;
    schemaNotesLink.right = p2Spans;
    cur                   = store.addLink(cur, std::move(schemaNotesLink));
  }

  // Slice genesis and populate standardized settings
  cur = initializeSystemStoreGenesis(store, kind, cur);
  cur = ensureAllSettings(store, cur, kind);

  store.repointCurrentVersion(cur);
  store.setVersionAnnotation(
      cur, {.alias       = "default",
            .description = "System default " + std::string(systemDocName(kind)),
            .tag         = "system",
            .timestamp   = ""});
}

// -----------------------------------------------------------------------------
// SystemStoreModel Implementation
// -----------------------------------------------------------------------------

SystemStoreModel
SystemStoreModel::fromStore(const Store &store,
                            const std::optional<MicroversionId> version) {
  if (store.opCount() == 0) {
    SystemStoreModel model;
    model.isValid_ = false;
    model.error_   = "Store has no operations or home cell";
    return model;
  }
  const auto ver      = version.value_or(store.primaryCurrentVersion());
  const auto manifold = store.rebuildManifold(ver);
  const auto &reader  = static_cast<const SpanReader &>(store);
  return fromManifold(manifold, std::nullopt, &reader);
}

namespace {
struct NullSpanReader final : public SpanReader {
  [[nodiscard]] std::string read(const PrimediaSpan & /*span*/) const override {
    return {};
  }
};
} // namespace

template <typename ManifoldT>
SystemStoreModel
SystemStoreModel::fromManifold(const ManifoldT &manifold,
                               std::optional<zigzag::CellRef> homeCell,
                               const SpanReader *reader) {
  SystemStoreModel model;
  if (reader == nullptr && manifold.store() != nullptr) {
    reader = manifold.store();
  }
  static const NullSpanReader kNullReader;
  if (reader == nullptr) {
    reader = &kNullReader;
  }

  if (!homeCell) homeCell = manifold.home();
  if (!homeCell || !manifold.contains(*homeCell)) {
    model.isValid_ = false;
    model.error_   = "Manifold does not contain a home cell";
    return model;
  }

  const auto dim = [&](const std::string_view name) {
    return manifold.dimensionNamed(name, *reader);
  };
  const auto varsDim      = dim(kDimVars);
  const auto valuesDim    = dim(kDimValues);
  const auto groupsDim    = dim(kDimGroups);
  const auto subgroupsDim = dim(kDimSubgroups);
  const auto notesDim     = dim(kDimNotes);
  const auto schemasDim   = dim(kDimSchemas);
  const auto altsDim      = dim(kDimAlternates);
  const auto defaultDim   = dim(kDimDefault);
  const auto minDim       = dim(kDimMin);
  const auto maxDim       = dim(kDimMax);
  const auto cloneDim     = dim(kDimClone);
  const auto argsDim      = dim(kDimArgs);

  const auto text = [&](const zigzag::CellRef cell) {
    return manifold.textOf(cell, *reader);
  };
  const auto noteOf = [&](const zigzag::CellRef cell) {
    return zigzag::step(manifold, cell, notesDim).transform(text);
  };
  const auto valueOf = [&](const zigzag::CellRef cell) {
    return cellValueOf(manifold, cell, *reader);
  };

  // The home cell is the head of the d.vars rank, wherever the caller
  // pointed into it.
  homeCell = zigzag::rankTail(manifold, homeCell, varsDim, zigzag::Negward);

  model.storeDesc_ = noteOf(*homeCell).value_or(text(*homeCell));

  // Read group hierarchy recursively
  std::function<SettingGroup(zigzag::CellRef)> readGroupNode =
      [&](const zigzag::CellRef gCell) -> SettingGroup {
    std::vector<SettingGroup> childSubgroups;
    if (const auto head = zigzag::step(manifold, gCell, subgroupsDim)) {
      childSubgroups = zigzag::rank(manifold, *head, groupsDim) |
                       std::views::transform(readGroupNode) |
                       std::ranges::to<std::vector>();
    }
    return SettingGroup{
        .name               = text(gCell),
        .groupCell          = gCell,
        .memberSettingNames = zigzag::rankAfter(manifold, gCell, varsDim) |
                              std::views::transform(text) |
                              std::ranges::to<std::vector>(),
        .childSubgroups = std::move(childSubgroups),
    };
  };

  model.groups_ = zigzag::rankAfter(manifold, homeCell, groupsDim) |
                  std::views::transform(readGroupNode) |
                  std::ranges::to<std::vector>();

  // Where each master setting hangs, read off the group cells: a master's
  // clone sits on d.vars under its group and d.clone leads back to the master.
  // The path is therefore what the store holds, not a reading of the name.
  struct Placement {
    std::vector<std::string> path;
    std::string leaf;
  };
  std::unordered_map<zigzag::CellRef, Placement> placements;
  if (cloneDim) {
    std::function<void(const zigzag::CellRef, std::vector<std::string>)> place =
        [&](const zigzag::CellRef gCell, std::vector<std::string> path) {
          for (const auto clone : zigzag::rankAfter(manifold, gCell, varsDim)) {
            if (const auto master =
                    manifold.linked(clone, *cloneDim, zigzag::DimVector::NEG)) {
              placements.emplace(*master, Placement{path, text(clone)});
            }
          }
          if (const auto head = zigzag::step(manifold, gCell, subgroupsDim)) {
            for (const auto sub : zigzag::rank(manifold, *head, groupsDim)) {
              auto below = path;
              below.push_back(text(sub));
              place(sub, std::move(below));
            }
          }
        };
    for (const auto top : zigzag::rankAfter(manifold, homeCell, groupsDim)) {
      std::vector<std::string> path;
      if (const auto name = text(top); !name.empty()) path.push_back(name);
      place(top, std::move(path));
    }
  }

  // One alternative schema: the type clones on d.schemas after its blank
  // cell, each with its default on d.default when it has one.
  const auto shapeOf = [&](const zigzag::CellRef blank) {
    SettingSchemaShape shape;
    for (const auto typeClone :
         zigzag::rankAfter(manifold, blank, schemasDim)) {
      shape.expectedTypes.push_back(text(typeClone));
      if (const auto def = zigzag::step(manifold, typeClone, defaultDim)) {
        shape.defaultValues.push_back(valueOf(*def));
      }
      const auto boundOf = [&](const std::optional<zigzag::DimRef> dimension) {
        return zigzag::step(manifold, typeClone, dimension)
            .transform(valueOf)
            .and_then([](const CellValue &value) {
              const auto *const n = std::get_if<std::int64_t>(&value);
              return n != nullptr ? std::optional{*n} : std::nullopt;
            });
      };
      shape.bounds.push_back({.min = boundOf(minDim), .max = boundOf(maxDim)});
    }
    return shape;
  };

  // Read master settings along d.vars
  for (const auto setCell : zigzag::rankAfter(manifold, homeCell, varsDim)) {
    SettingEntry entry;
    entry.nameCell = setCell;
    entry.name     = text(setCell);
    if (const auto placed = placements.find(setCell);
        placed != placements.end()) {
      entry.groupPath = placed->second.path;
      entry.leafName  = placed->second.leaf;
    } else {
      // A store with no clone cells for this setting: the name is all there is.
      entry.groupPath = splitTokens(entry.name, '.');
      if (!entry.groupPath.empty()) {
        entry.leafName = entry.groupPath.back();
        entry.groupPath.pop_back();
      }
    }
    if (argsDim) {
      entry.args = zigzag::rankAfter(manifold, setCell, *argsDim) |
                   std::views::transform(text) | std::ranges::to<std::vector>();
    }
    entry.notes = noteOf(setCell).value_or(std::string{});

    // The alternatives hang off the first blank on d.schemas, chained along
    // d.alternates. A store without d.alternates still has its first one.
    const auto firstBlank = zigzag::step(manifold, setCell, schemasDim);
    if (!altsDim) {
      if (firstBlank) {
        entry.schema.alternatives.push_back(shapeOf(*firstBlank));
      }
    } else if (firstBlank) {
      entry.schema.alternatives = zigzag::rank(manifold, *firstBlank, altsDim) |
                                  std::views::transform(shapeOf) |
                                  std::ranges::to<std::vector>();
    }

    // Active values along d.values
    entry.value.valueCells = zigzag::rankAfter(manifold, setCell, valuesDim) |
                             std::ranges::to<std::vector>();
    entry.value.elements = entry.value.valueCells |
                           std::views::transform(valueOf) |
                           std::ranges::to<std::vector>();

    // Validate
    std::string err;
    // Types only: a bound is a write-time rule (see validate).
    if (!validateWith(entry.schema, entry.value.elements, &err, false)) {
      entry.isValid         = false;
      entry.validationError = err;
      model.isValid_        = false;
      if (model.error_.empty()) {
        model.error_ = "Setting '" + entry.name + "': " + err;
      }
    }

    model.settings_.push_back(std::move(entry));
  }

  return model;
}

template SystemStoreModel
SystemStoreModel::fromManifold<zigzag::Manifold>(const zigzag::Manifold &,
                                                 std::optional<zigzag::CellRef>,
                                                 const SpanReader *);
template SystemStoreModel SystemStoreModel::fromManifold<zigzag::ArenaManifold>(
    const zigzag::ArenaManifold &, std::optional<zigzag::CellRef>,
    const SpanReader *);

gleditor::cpp26::optional<const SettingEntry &>
SystemStoreModel::find(const std::string_view name) const noexcept {
  return gleditor::findRef(
      settings_, [name](const SettingEntry &s) { return s.name == name; });
}

gleditor::cpp26::optional<const SettingEntry &>
SystemStoreModel::findIn(const std::span<const std::string> groupPath,
                         const std::string_view leaf) const noexcept {
  return gleditor::findRef(settings_, [&](const SettingEntry &s) {
    return s.leafName == leaf && std::ranges::equal(s.groupPath, groupPath);
  });
}

namespace {
const CellValue *findDefaultSettingValue(const std::string_view name) {
  static const auto defaultsMap = []() {
    std::unordered_map<std::string, CellValue> m;
    for (int k = 0; k < static_cast<int>(SystemDocKind::Count); ++k) {
      for (const auto &spec :
           defaultSettingSpecs(static_cast<SystemDocKind>(k))) {
        if (!spec.schemas.empty() &&
            !spec.schemas.front().defaultValues.empty()) {
          m.emplace(spec.name, spec.schemas.front().defaultValues.front());
        }
      }
    }
    return m;
  }();
  const auto it = defaultsMap.find(std::string(name));
  return it != defaultsMap.end() ? &it->second : nullptr;
}
} // namespace

double SystemStoreModel::getDouble(const std::string_view name,
                                   const double fallback) const {
  const auto entry = find(name);
  if (entry.has_value() && !entry->value.elements.empty()) {
    return entry->value.asDouble(0, fallback);
  }
  if (entry.has_value() && !entry->schema.alternatives.empty() &&
      !entry->schema.alternatives.front().defaultValues.empty()) {
    const auto &el = entry->schema.alternatives.front().defaultValues.front();
    if (std::holds_alternative<double>(el)) {
      return std::get<double>(el);
    }
    if (std::holds_alternative<std::int64_t>(el)) {
      return static_cast<double>(std::get<std::int64_t>(el));
    }
    if (std::holds_alternative<bool>(el)) {
      return std::get<bool>(el) ? 1.0 : 0.0;
    }
  }
  if (const auto *def = findDefaultSettingValue(name)) {
    if (std::holds_alternative<double>(*def)) {
      return std::get<double>(*def);
    }
    if (std::holds_alternative<std::int64_t>(*def)) {
      return static_cast<double>(std::get<std::int64_t>(*def));
    }
    if (std::holds_alternative<bool>(*def)) {
      return std::get<bool>(*def) ? 1.0 : 0.0;
    }
  }
  return fallback;
}

std::int64_t SystemStoreModel::getInt64(const std::string_view name,
                                        const std::int64_t fallback) const {
  const auto entry = find(name);
  if (entry.has_value() && !entry->value.elements.empty()) {
    return entry->value.asInt64(0, fallback);
  }
  if (entry.has_value() && !entry->schema.alternatives.empty() &&
      !entry->schema.alternatives.front().defaultValues.empty()) {
    const auto &el = entry->schema.alternatives.front().defaultValues.front();
    if (std::holds_alternative<std::int64_t>(el)) {
      return std::get<std::int64_t>(el);
    }
    if (std::holds_alternative<double>(el)) {
      return static_cast<std::int64_t>(std::get<double>(el));
    }
    if (std::holds_alternative<bool>(el)) {
      return std::get<bool>(el) ? 1 : 0;
    }
  }
  if (const auto *def = findDefaultSettingValue(name)) {
    if (std::holds_alternative<std::int64_t>(*def)) {
      return std::get<std::int64_t>(*def);
    }
    if (std::holds_alternative<double>(*def)) {
      return static_cast<std::int64_t>(std::get<double>(*def));
    }
    if (std::holds_alternative<bool>(*def)) {
      return std::get<bool>(*def) ? 1 : 0;
    }
  }
  return fallback;
}

bool SystemStoreModel::getBool(const std::string_view name,
                               const bool fallback) const {
  const auto entry = find(name);
  if (entry.has_value() && !entry->value.elements.empty()) {
    return entry->value.asBool(0, fallback);
  }
  if (entry.has_value() && !entry->schema.alternatives.empty() &&
      !entry->schema.alternatives.front().defaultValues.empty()) {
    const auto &el = entry->schema.alternatives.front().defaultValues.front();
    if (std::holds_alternative<bool>(el)) {
      return std::get<bool>(el);
    }
    if (std::holds_alternative<std::int64_t>(el)) {
      return std::get<std::int64_t>(el) != 0;
    }
    if (std::holds_alternative<double>(el)) {
      return std::get<double>(el) != 0.0;
    }
  }
  if (const auto *def = findDefaultSettingValue(name)) {
    if (std::holds_alternative<bool>(*def)) {
      return std::get<bool>(*def);
    }
    if (std::holds_alternative<std::int64_t>(*def)) {
      return std::get<std::int64_t>(*def) != 0;
    }
    if (std::holds_alternative<double>(*def)) {
      return std::get<double>(*def) != 0.0;
    }
  }
  return fallback;
}

std::string SystemStoreModel::getString(const std::string_view name,
                                        const std::string_view fallback) const {
  const auto entry = find(name);
  if (entry.has_value() && !entry->value.elements.empty()) {
    return entry->value.asString(0, fallback);
  }
  if (entry.has_value() && !entry->schema.alternatives.empty() &&
      !entry->schema.alternatives.front().defaultValues.empty()) {
    const auto &el = entry->schema.alternatives.front().defaultValues.front();
    if (std::holds_alternative<std::string>(el)) {
      return std::get<std::string>(el);
    }
  }
  if (const auto *def = findDefaultSettingValue(name)) {
    if (std::holds_alternative<std::string>(*def)) {
      return std::get<std::string>(*def);
    }
  }
  return std::string{fallback};
}

std::vector<CellValue>
SystemStoreModel::getValues(const std::string_view name) const {
  const auto entry = find(name);
  return entry.has_value() ? entry->value.elements : std::vector<CellValue>{};
}

std::vector<double>
SystemStoreModel::getDoubleList(const std::string_view name) const {
  std::vector<double> result;
  const auto entry = find(name);
  if (entry.has_value()) {
    for (std::size_t i = 0; i < entry->value.elements.size(); ++i) {
      result.push_back(entry->value.asDouble(i));
    }
  }
  return result;
}

std::vector<std::int64_t>
SystemStoreModel::getInt64List(const std::string_view name) const {
  std::vector<std::int64_t> result;
  const auto entry = find(name);
  if (entry.has_value()) {
    for (std::size_t i = 0; i < entry->value.elements.size(); ++i) {
      result.push_back(entry->value.asInt64(i));
    }
  }
  return result;
}

std::vector<std::string>
SystemStoreModel::getStringList(const std::string_view name) const {
  std::vector<std::string> result;
  const auto entry = find(name);
  if (entry.has_value()) {
    for (std::size_t i = 0; i < entry->value.elements.size(); ++i) {
      result.push_back(entry->value.asString(i));
    }
  }
  return result;
}

bool SystemStoreModel::validate(const SettingSchema &schema,
                                const std::span<const CellValue> values,
                                std::string *const errOut) {
  return validateWith(schema, values, errOut, true);
}

bool SystemStoreModel::validate(const SettingSchema &schema,
                                const SettingValue &val,
                                std::string *const errOut) {
  return validate(schema, std::span<const CellValue>{val.elements}, errOut);
}

MicroversionId SystemStoreModel::updateSetting(
    Store &store, const std::optional<MicroversionId> parent,
    const std::string_view name, const std::span<const CellValue> values) {
  const auto curVer = parent.value_or(store.primaryCurrentVersion());
  const auto model  = fromStore(store, curVer);
  const auto entry  = model.find(name);
  if (!entry) {
    throw std::invalid_argument("Setting '" + std::string(name) +
                                "' not found in store");
  }

  return updateEntry(store, curVer, *entry, values);
}

MicroversionId
SystemStoreModel::updateEntry(Store &store, const MicroversionId curVer,
                              const SettingEntry &entry_,
                              const std::span<const CellValue> values) {
  const auto *entry           = &entry_;
  const std::string_view name = entry_.name;
  std::string err;
  if (!validate(entry->schema, values, &err)) {
    throw std::invalid_argument("Schema violation for setting '" +
                                std::string(name) + "': " + err);
  }

  std::optional<zigzag::Manifold> folded;
  if (const auto act = store.manifoldAt(curVer)) {
    folded = **act;
  } else {
    folded = store.rebuildManifold(curVer);
  }
  const zigzag::Manifold *m = &folded.value();
  const auto &reader        = static_cast<const SpanReader &>(store);
  const auto valuesDim      = m->dimensionNamed(kDimValues, reader);

  auto cur = curVer;
  if (entry->value.valueCells.size() == values.size()) {
    for (std::size_t i = 0; i < values.size(); ++i) {
      const auto c  = entry->value.valueCells[i];
      const auto &v = values[i];
      if (std::holds_alternative<double>(v)) {
        cur = store.setScalar(cur, c, std::get<double>(v));
      } else if (std::holds_alternative<std::int64_t>(v)) {
        cur = store.setScalar(cur, c, std::get<std::int64_t>(v));
      } else if (std::holds_alternative<bool>(v)) {
        cur = store.setScalar(cur, c, std::get<bool>(v));
      } else {
        cur = store.setCellText(cur, c, std::get<std::string>(v));
      }
      folded = store.rebuildManifold(cur);
      m      = &folded.value();
    }
  } else {
    // Relink rank of values. Without d.values there is no rank to relink
    // onto, and a SetLink along noCell is an operation every fold refuses.
    if (!valuesDim) {
      throw std::invalid_argument("Setting '" + std::string(name) +
                                  "': store has no " + std::string(kDimValues) +
                                  " dimension");
    }
    auto prev = entry->nameCell;
    for (const auto &v : values) {
      zigzag::CellRef valRef{zigzag::noCell};
      cur    = makeValueCell(store, cur, v, valRef);
      folded = store.rebuildManifold(cur);
      m      = &folded.value();
      cur =
          store.setLink(cur, prev, *valuesDim, zigzag::DimVector::POS, valRef);
      prev = valRef;
    }
  }

  return cur;
}

MicroversionId
SystemStoreModel::resetToDefault(Store &store,
                                 const std::optional<MicroversionId> parent,
                                 const std::string_view name) {
  auto curVer      = parent.value_or(store.primaryCurrentVersion());
  const auto model = fromStore(store, curVer);
  const auto entry = model.find(name);
  if (!entry) {
    throw std::invalid_argument("Setting '" + std::string(name) +
                                "' not found in store");
  }
  if (entry->schema.alternatives.empty() ||
      entry->schema.alternatives[0].defaultValues.empty()) {
    return curVer;
  }
  return updateSetting(store, curVer, name,
                       entry->schema.alternatives[0].defaultValues);
}

std::vector<CellValue> getSetting(const Store &store,
                                  const std::string_view name) {
  const auto model = SystemStoreModel::fromStore(store);
  return model.getValues(name);
}

MicroversionId setSetting(Store &store,
                          const std::optional<MicroversionId> parent,
                          const std::string_view name,
                          const std::span<const CellValue> values) {
  return SystemStoreModel::updateSetting(store, parent, name, values);
}

MicroversionId setSettingIn(Store &store,
                            const std::optional<MicroversionId> parent,
                            const std::span<const std::string> groupPath,
                            const std::string_view leaf,
                            const CellValue &value) {
  const auto version = parent.value_or(store.primaryCurrentVersion());
  const auto model   = SystemStoreModel::fromStore(store, version);
  const auto entry   = model.findIn(groupPath, leaf);
  if (!entry) {
    throw std::invalid_argument("Setting '" + std::string(leaf) +
                                "' not found in its group");
  }
  return SystemStoreModel::updateEntry(store, version, *entry,
                                       std::span<const CellValue>{&value, 1});
}

void requireKeymapShape(const Store &store) {
  if (store.opCount() == 0 || !store.homeCell()) return;
  const auto manifold = store.rebuildManifold(store.primaryCurrentVersion());
  const auto resolves = [&](const std::string_view name) {
    return manifold.dimensionNamed(name, store).has_value();
  };
  const bool readable = std::ranges::all_of(
      std::array{kDimVars, kDimValues, kDimGroups, kDimSubgroups, kDimClone},
      resolves);
  if (readable && !resolves(kDimArgs)) {
    throw KeymapShapeUnreadable(
        "the keymap has no d.args dimension: it was written before a "
        "binding's call arguments were cells, and it may name them in the "
        "binding's own name");
  }
}

MicroversionId resetSettingToDefault(Store &store,
                                     const std::optional<MicroversionId> parent,
                                     const std::string_view name) {
  return SystemStoreModel::resetToDefault(store, parent, name);
}

// -----------------------------------------------------------------------------
// Config Struct fromStore Loaders & Keymap Resolution
// -----------------------------------------------------------------------------

namespace {
struct ActionAlias {
  std::string_view legacy;
  std::string_view canonical;
};

constexpr ActionAlias kActionAliases[] = {
    // Xuzz Core Actions
    {.legacy = "quit", .canonical = "std:xuzz/quit"},
    {.legacy = "save", .canonical = "std:xuzz/save"},
    {.legacy = "close", .canonical = "std:xuzz/close"},
    {.legacy = "next-doc", .canonical = "std:xuzz/next_doc"},
    {.legacy = "prev-doc", .canonical = "std:xuzz/prev_doc"},
    {.legacy = "doc-1", .canonical = "std:xuzz/doc_1"},
    {.legacy = "doc-2", .canonical = "std:xuzz/doc_2"},
    {.legacy = "doc-3", .canonical = "std:xuzz/doc_3"},
    {.legacy = "doc-4", .canonical = "std:xuzz/doc_4"},
    {.legacy = "doc-5", .canonical = "std:xuzz/doc_5"},
    {.legacy = "doc-6", .canonical = "std:xuzz/doc_6"},
    {.legacy = "doc-7", .canonical = "std:xuzz/doc_7"},
    {.legacy = "doc-8", .canonical = "std:xuzz/doc_8"},
    {.legacy = "doc-9", .canonical = "std:xuzz/doc_9"},
    {.legacy = "back", .canonical = "std:xuzz/back"},
    {.legacy = "new-doc", .canonical = "std:xuzz/new_doc"},
    {.legacy = "std:xudu/new_doc", .canonical = "std:xuzz/new_doc"},
    {.legacy = "forward", .canonical = "std:xuzz/forward"},
    {.legacy = "open-doc", .canonical = "std:xuzz/open_doc"},
    {.legacy = "close-doc", .canonical = "std:xuzz/close"},
    {.legacy = "onion-skin", .canonical = "std:xuzz/onion_skin"},
    {.legacy = "pouch-toggle", .canonical = "std:xuzz/pouch_toggle"},
    {.legacy = "pouch-toggle-f2", .canonical = "std:xuzz/pouch_toggle_f2"},
    {.legacy = "telescope-toggle", .canonical = "std:xuzz/telescope_toggle"},
    {.legacy    = "telescope-toggle-f3",
     .canonical = "std:xuzz/telescope_toggle_f3"},
    {.legacy    = "evidence-case-toggle",
     .canonical = "std:xuzz/evidence_case_toggle"},
    {.legacy    = "tension-physics-toggle",
     .canonical = "std:xuzz/tension_physics_toggle"},
    {.legacy    = "unlock-transcopyright",
     .canonical = "std:xuzz/unlock_transcopyright_ctrl_u"},
    {.legacy    = "unlock-transcopyright-f5",
     .canonical = "std:xuzz/unlock_transcopyright_f5"},
    {.legacy    = "unlock-transcopyright-ctrl-u",
     .canonical = "std:xuzz/unlock_transcopyright_ctrl_u"},
    {.legacy = "scrub-forward", .canonical = "std:xuzz/scrub_forward"},
    {.legacy = "scrub-backward", .canonical = "std:xuzz/scrub_backward"},
    {.legacy = "transclude", .canonical = "std:xuzz/transclude"},
    {.legacy = "xanalink", .canonical = "std:xuzz/xanalink"},
    {.legacy = "cancel-link", .canonical = "std:xuzz/cancel_link"},
    {.legacy = "beams", .canonical = "std:xuzz/beams"},
    {.legacy = "sworph", .canonical = "std:xuzz/sworph"},
    {.legacy = "publish", .canonical = "std:xuzz/publish"},
    {.legacy = "history", .canonical = "std:xuzz/history"},
    {.legacy = "delete", .canonical = "std:xuzz/delete"},
    {.legacy = "page-break", .canonical = "std:xuzz/page_break"},
    {.legacy = "hypertime-map", .canonical = "std:xuzz/hypertime_map"},
    {.legacy = "map", .canonical = "std:xuzz/hypertime_map"},
    {.legacy = "scrub-back", .canonical = "std:xuzz/scrub_backward"},
    {.legacy = "radial-menu", .canonical = "std:xuzz/radial_menu"},
    {.legacy = "pouch-drop", .canonical = "std:xuzz/pouch_drop"},
    {.legacy    = "pouch-drop-to-link-left",
     .canonical = "std:xuzz/pouch_drop_to_link_left"},
    {.legacy    = "pouch-drop-to-link-right",
     .canonical = "std:xuzz/pouch_drop_to_link_right"},
    {.legacy = "pouch-drop-notes", .canonical = "std:xuzz/pouch_drop_notes"},
    {.legacy    = "pouch-drop-scratch",
     .canonical = "std:xuzz/pouch_drop_scratch"},
    {.legacy = "pouch-drop-left", .canonical = "std:xuzz/pouch_drop_left"},
    {.legacy = "pouch-drop-right", .canonical = "std:xuzz/pouch_drop_right"},
    {.legacy = "forge-clasp", .canonical = "std:xuzz/forge_clasp"},
    {.legacy = "format-bold", .canonical = "std:xuzz/format_bold"},
    {.legacy = "format-italic", .canonical = "std:xuzz/format_italic"},
    {.legacy = "format-underline", .canonical = "std:xuzz/format_underline"},
    {.legacy    = "format-strikethrough",
     .canonical = "std:xuzz/format_strikethrough"},
    {.legacy    = "format-superscript",
     .canonical = "std:xuzz/format_superscript"},
    {.legacy = "format-subscript", .canonical = "std:xuzz/format_subscript"},
    {.legacy = "save-document", .canonical = "std:xuzz/save"},
    {.legacy = "std:xudu/save_document", .canonical = "std:xuzz/save"},
    {.legacy = "std:xuzz/save_document", .canonical = "std:xuzz/save"},
    {.legacy = "export-osmic", .canonical = "std:xuzz/export_osmic"},
    {.legacy = "insert-break", .canonical = "std:xuzz/page_break"},
    {.legacy = "std:xudu/insert_break", .canonical = "std:xuzz/page_break"},
    {.legacy = "std:xudu/page_break", .canonical = "std:xuzz/page_break"},
    {.legacy = "std:xuzz/insert_break", .canonical = "std:xuzz/page_break"},
    {.legacy = "clear-bench", .canonical = "std:xuzz/clear_bench"},
    {.legacy = "std:xudu/quit", .canonical = "std:xuzz/quit"},
    {.legacy = "std:xudu/save", .canonical = "std:xuzz/save"},
    {.legacy = "std:xudu/close", .canonical = "std:xuzz/close"},

    // Zigzag Visualizer & Pure Vortex Actions
    {.legacy    = "view-mode-content-1",
     .canonical = "std:ui/view_mode_content_1"},
    {.legacy    = "view-mode-content-v",
     .canonical = "std:ui/view_mode_content_v"},
    {.legacy = "view-mode-topology", .canonical = "std:ui/view_mode_topology"},
    {.legacy    = "view-mode-topology-t",
     .canonical = "std:ui/view_mode_topology_t"},
    {.legacy = "bundle-execution", .canonical = "std:ui/bundle_execution"},
    {.legacy = "bundle-scope", .canonical = "std:ui/bundle_scope"},
    {.legacy = "bundle-contract", .canonical = "std:ui/bundle_contract"},
    {.legacy = "bundle-logic", .canonical = "std:ui/bundle_logic"},
    {.legacy = "bundle-stdlib", .canonical = "std:ui/bundle_stdlib"},
    {.legacy = "bundle-cycle", .canonical = "std:ui/bundle_cycle"},
    {.legacy = "toggle-palette", .canonical = "std:ui/toggle_palette"},
    {.legacy    = "vql-translate-attach",
     .canonical = "std:ui/vql_translate_attach"},
    {.legacy = "toggle-command-bar", .canonical = "std:ui/toggle_command_bar"},
    {.legacy    = "open-command-bar-slash",
     .canonical = "std:ui/open_command_bar_slash"},
    {.legacy    = "open-command-bar-colon",
     .canonical = "std:ui/open_command_bar_colon"},
    {.legacy = "confirm-action", .canonical = "std:ui/confirm_action"},
    {.legacy = "dismiss-overlay", .canonical = "std:ui/dismiss_overlay"},
    {.legacy = "step-x-pos", .canonical = "std:nav/step_x_pos"},
    {.legacy = "step-x-neg", .canonical = "std:nav/step_x_neg"},
    {.legacy = "step-y-pos", .canonical = "std:nav/step_y_pos"},
    {.legacy = "step-y-neg", .canonical = "std:nav/step_y_neg"},
    {.legacy = "step-z-pos", .canonical = "std:nav/step_z_pos"},
    {.legacy = "step-z-neg", .canonical = "std:nav/step_z_neg"},
    {.legacy = "swap-xy", .canonical = "std:ui/swap_axes"},
    {.legacy = "cycle-dims-forward", .canonical = "std:ui/cycle_dims_forward"},
    {.legacy    = "cycle-dims-backward",
     .canonical = "std:ui/cycle_dims_backward"},
    {.legacy = "jump-home", .canonical = "std:nav/jump_home"},
    {.legacy = "hop-head", .canonical = "std:nav/hop_head"},
    {.legacy = "hop-tail", .canonical = "std:nav/hop_tail"},
    {.legacy = "duplicate-focus-cell", .canonical = "std:zigzag/duplicate"},
    {.legacy = "rasterize-print", .canonical = "std:zigzag/rasterize_print"},
    {.legacy    = "export-link-package",
     .canonical = "std:zigzag/export_link_package"},
    {.legacy    = "insert-cell-x-pos",
     .canonical = "std:zigzag/insert_cell_x_pos"},
    {.legacy    = "insert-cell-x-neg",
     .canonical = "std:zigzag/insert_cell_x_neg"},
    {.legacy    = "insert-cell-y-pos",
     .canonical = "std:zigzag/insert_cell_y_pos"},
    {.legacy    = "insert-cell-y-neg",
     .canonical = "std:zigzag/insert_cell_y_neg"},
    {.legacy = "unlink-x-pos", .canonical = "std:zigzag/unlink_x_pos"},
    {.legacy = "unlink-x-neg", .canonical = "std:zigzag/unlink_x_neg"},
    {.legacy    = "delete-focus-cell",
     .canonical = "std:zigzag/delete_focus_cell"},
    {.legacy    = "delete-focus-cell-bksp",
     .canonical = "std:zigzag/delete_focus_cell_bksp"},
    {.legacy = "save-store", .canonical = "std:zigzag/save_store"},

    // Xuzz Zigzag Presentation Actions
    {.legacy    = "zigzag-toggle-palette",
     .canonical = "std:ui/zigzag_toggle_palette"},
    {.legacy    = "zigzag-vql-translate-attach",
     .canonical = "std:ui/zigzag_vql_translate_attach"},
    {.legacy    = "zigzag-toggle-command-bar",
     .canonical = "std:ui/zigzag_toggle_command_bar"},
    {.legacy    = "zigzag-open-command-bar-slash",
     .canonical = "std:ui/zigzag_open_command_bar_slash"},
    {.legacy    = "zigzag-open-command-bar-colon",
     .canonical = "std:ui/zigzag_open_command_bar_colon"},
    {.legacy    = "zigzag-view-mode-content",
     .canonical = "std:ui/zigzag_view_mode_content"},
    {.legacy    = "zigzag-view-mode-topology",
     .canonical = "std:ui/zigzag_view_mode_topology"},
    {.legacy    = "zigzag-bundle-execution",
     .canonical = "std:ui/zigzag_bundle_execution"},
    {.legacy    = "zigzag-bundle-scope",
     .canonical = "std:ui/zigzag_bundle_scope"},
    {.legacy    = "zigzag-bundle-contract",
     .canonical = "std:ui/zigzag_bundle_contract"},
    {.legacy    = "zigzag-bundle-logic",
     .canonical = "std:ui/zigzag_bundle_logic"},
    {.legacy    = "zigzag-bundle-stdlib",
     .canonical = "std:ui/zigzag_bundle_stdlib"},
    {.legacy    = "zigzag-bundle-cycle",
     .canonical = "std:ui/zigzag_bundle_cycle"},
    {.legacy = "zigzag-swap-xy", .canonical = "std:ui/zigzag_swap_xy"},
    {.legacy    = "zigzag-cycle-dims-forward",
     .canonical = "std:ui/zigzag_cycle_dims_forward"},
    {.legacy    = "zigzag-cycle-dims-backward",
     .canonical = "std:ui/zigzag_cycle_dims_backward"},
    {.legacy = "zigzag-jump-home", .canonical = "std:nav/zigzag_jump_home"},
    {.legacy = "zigzag-hop-head", .canonical = "std:nav/zigzag_hop_head"},
    {.legacy = "zigzag-hop-tail", .canonical = "std:nav/zigzag_hop_tail"},
    {.legacy    = "zigzag-duplicate-cell",
     .canonical = "std:zigzag/zigzag_duplicate_cell"},
    {.legacy    = "zigzag-save-store",
     .canonical = "std:zigzag/zigzag_save_store"},
    {.legacy = "zigzag-step-x-pos", .canonical = "std:nav/zigzag_step_x_pos"},
    {.legacy = "zigzag-step-x-neg", .canonical = "std:nav/zigzag_step_x_neg"},
    {.legacy = "zigzag-step-y-pos", .canonical = "std:nav/zigzag_step_y_pos"},
    {.legacy = "zigzag-step-y-neg", .canonical = "std:nav/zigzag_step_y_neg"},
    {.legacy = "zigzag-step-z-pos", .canonical = "std:nav/zigzag_step_z_pos"},
    {.legacy = "zigzag-step-z-neg", .canonical = "std:nav/zigzag_step_z_neg"},
};
} // namespace

std::string_view keymapScope(const std::string_view action) {
  const auto slash = action.find('/');
  if (std::string_view::npos == slash) {
    return {};
  }
  const auto family = action.substr(0, slash);
  if (action.substr(slash + 1).starts_with("zigzag_")) {
    return {};
  }
  if ("std:nav" == family || "std:ui" == family || "std:zigzag" == family) {
    return kKeyScopeZigzag;
  }
  if ("std:edit" == family) {
    return kKeyScopeDocument;
  }
  return {};
}

std::string_view canonicalKeymapAction(const std::string_view action) {
  for (const auto &alias : kActionAliases) {
    if (alias.legacy == action) {
      return alias.canonical;
    }
  }
  return action;
}

std::string_view legacyKeymapAction(const std::string_view action) {
  for (const auto &alias : kActionAliases) {
    if (alias.canonical == action) {
      return alias.legacy;
    }
  }
  return action;
}

std::optional<std::string>
KeymapConfig::bindingFor(const std::string_view action) const {
  const auto canon  = canonicalKeymapAction(action);
  const auto legacy = legacyKeymapAction(action);
  for (const auto &[act, key] : bindings) {
    if (act == action || act == canon || act == legacy) {
      return key;
    }
  }
  return std::nullopt;
}

KeymapConfig KeymapConfig::fromStore(const Store &store) {
  KeymapConfig cfg;
  if (store.opCount() == 0 || !store.homeCell()) {
    return cfg;
  }
  const auto model = SystemStoreModel::fromStore(store);
  for (const auto &s : model.settings()) {
    if (s.name == settings::kModalGlobalCommands) {
      cfg.modalGlobalCommands = s.args;
    } else if (s.groupPath.size() == 1 &&
               s.groupPath.front() == kKeymapMacroGroup) {
      // A macro's value is a query, not a key combination; the host loads it.
      continue;
    } else {
      cfg.bindings.emplace_back(s.name, s.value.asString(0));
      if (!s.args.empty()) {
        cfg.arguments.emplace(s.name, s.args);
      }
    }
  }
  return cfg;
}

SettingsConfig SettingsConfig::fromStore(const Store &store) {
  SettingsConfig cfg;
  if (store.opCount() == 0 || !store.homeCell()) {
    return cfg;
  }
  const auto model = SystemStoreModel::fromStore(store);
  cfg.fontSize     = static_cast<float>(
      model.getDouble(settings::kFontSize, static_cast<double>(cfg.fontSize)));
  cfg.fontFamily      = model.getString(settings::kFontFamily, cfg.fontFamily);
  cfg.lineHeight      = static_cast<float>(model.getDouble(
      settings::kLineHeight, static_cast<double>(cfg.lineHeight)));
  cfg.autoSaveSeconds = static_cast<std::uint32_t>(
      model.getInt64(settings::kAutoSaveSeconds,
                     static_cast<std::int64_t>(cfg.autoSaveSeconds)));
  const auto colour = [&model](const std::string_view name,
                               const std::uint32_t fallback) {
    const auto value = model.getInt64(name, fallback);
    return value >= 0 && value <= std::numeric_limits<std::uint32_t>::max()
               ? static_cast<std::uint32_t>(value)
               : fallback;
  };
  cfg.pagePaperColour = colour(settings::kPagePaperColour, cfg.pagePaperColour);
  cfg.pageInkColour   = colour(settings::kPageInkColour, cfg.pageInkColour);
  cfg.theme           = model.getString(settings::kTheme, cfg.theme);
  const auto bgRgb    = model.getDoubleList(settings::kThemeBackground);
  if (bgRgb.size() == 3) {
    cfg.themeBackgroundRgb = bgRgb;
  }
  return cfg;
}

LayoutConfig LayoutConfig::fromStore(const Store &store) {
  LayoutConfig cfg;
  if (store.opCount() == 0 || !store.homeCell()) {
    return cfg;
  }
  const auto model = SystemStoreModel::fromStore(store);

  cfg.columns        = static_cast<std::uint32_t>(model.getInt64(
      settings::kColumns, static_cast<std::int64_t>(cfg.columns)));
  cfg.pageWidthPx    = static_cast<float>(model.getDouble(
      settings::kPageWidthPx, static_cast<double>(cfg.pageWidthPx)));
  cfg.pageHeightPx   = static_cast<float>(model.getDouble(
      settings::kPageHeightPx, static_cast<double>(cfg.pageHeightPx)));
  cfg.readableTextPx = static_cast<float>(model.getDouble(
      settings::kReadableTextPx, static_cast<double>(cfg.readableTextPx)));
  cfg.transclusionPrisms =
      model.getBool(settings::kTransclusionPrisms, cfg.transclusionPrisms);
  cfg.transclusionLoom =
      model.getBool(settings::kTransclusionLoom, cfg.transclusionLoom);
  cfg.xanalinkRibbons =
      model.getBool(settings::kXanalinkRibbons, cfg.xanalinkRibbons);

  const auto dockStr = model.getString(settings::kPouchDock, "right");
  cfg.pouchDock      = (dockStr == "left") ? PouchDock::Left : PouchDock::Right;

  cfg.physics.kRepel           = static_cast<float>(model.getDouble(
      settings::kPhysicsKRepel, static_cast<double>(cfg.physics.kRepel)));
  cfg.physics.kPlane           = static_cast<float>(model.getDouble(
      settings::kPhysicsKPlane, static_cast<double>(cfg.physics.kPlane)));
  cfg.physics.kAlign           = static_cast<float>(model.getDouble(
      settings::kPhysicsKAlign, static_cast<double>(cfg.physics.kAlign)));
  cfg.physics.kTier            = static_cast<float>(model.getDouble(
      settings::kPhysicsKTier, static_cast<double>(cfg.physics.kTier)));
  cfg.physics.kDamping         = static_cast<float>(model.getDouble(
      settings::kPhysicsKDamping, static_cast<double>(cfg.physics.kDamping)));
  cfg.physics.backgroundDepthZ = static_cast<float>(
      model.getDouble(settings::kPhysicsBackgroundDepthZ,
                      static_cast<double>(cfg.physics.backgroundDepthZ)));
  cfg.physics.defaultGap = static_cast<float>(
      model.getDouble(settings::kPhysicsDefaultGap,
                      static_cast<double>(cfg.physics.defaultGap)));
  cfg.physics.settleVelocityThreshold = static_cast<float>(model.getDouble(
      settings::kPhysicsSettleVelocityThreshold,
      static_cast<double>(cfg.physics.settleVelocityThreshold)));
  cfg.physics.maxForce                = static_cast<float>(model.getDouble(
      settings::kPhysicsMaxForce, static_cast<double>(cfg.physics.maxForce)));
  cfg.physics.maxVelocity             = static_cast<float>(
      model.getDouble(settings::kPhysicsMaxVelocity,
                                  static_cast<double>(cfg.physics.maxVelocity)));
  cfg.physics.timeStep = static_cast<float>(model.getDouble(
      settings::kPhysicsTimeStep, static_cast<double>(cfg.physics.timeStep)));

  const auto curveNumber = [&](std::string_view key, float fallback, float low,
                               float high) {
    const double value = model.getDouble(key, fallback);
    return std::isfinite(value) ? static_cast<float>(std::clamp(
                                      value, double(low), double(high)))
                                : fallback;
  };
  cfg.beams.connectorWidthOfLine = curveNumber(
      "beams.connectorWidthOfLine", cfg.beams.connectorWidthOfLine, .04F, .5F);
  cfg.beams.gutterMinimumWidthOfLine = curveNumber(
      "beams.gutterMinimumWidthOfLine", cfg.beams.gutterMinimumWidthOfLine,
      .04F, cfg.beams.connectorWidthOfLine);
  cfg.beams.bracketWidthOfLine = curveNumber(
      "beams.bracketWidthOfLine", cfg.beams.bracketWidthOfLine, .04F, .3F);
  cfg.beams.anchorReachSeconds = curveNumber(
      "beams.anchorReachSeconds", cfg.beams.anchorReachSeconds, 0.F, 2.F);
  cfg.beams.anchorReducedMotion =
      model.getBool("beams.anchorReducedMotion", false);
  cfg.beams.bracketInkShare =
      curveNumber("beams.bracketInkShare", cfg.beams.bracketInkShare, .2F, 1.F);
  cfg.beams.inactiveLinkAlpha = curveNumber(
      "beams.inactiveLinkAlpha", cfg.beams.inactiveLinkAlpha, .15F, .8F);
  cfg.beams.curveHandleShare = curveNumber(
      "beams.curveHandleShare", cfg.beams.curveHandleShare, .05F, .45F);
  cfg.beams.curveWeight =
      curveNumber("beams.curveWeight", cfg.beams.curveWeight, .25F, 4.F);
  cfg.beams.gatheringShare =
      curveNumber("beams.gatheringShare", cfg.beams.gatheringShare, .1F, .4F);
  cfg.beams.curveSegments   = static_cast<std::size_t>(std::clamp<std::int64_t>(
      model.getInt64("beams.curveSegments", 32), 8, 256));
  cfg.beams.bandStrandLimit = static_cast<std::uint32_t>(
      model.getInt64(settings::kBeamsBandStrandLimit,
                     static_cast<std::int64_t>(cfg.beams.bandStrandLimit)));
  cfg.beams.bandStrandPitch = static_cast<float>(
      model.getDouble(settings::kBeamsBandStrandPitch,
                      static_cast<double>(cfg.beams.bandStrandPitch)));
  cfg.beams.bandFillAlpha = static_cast<float>(
      model.getDouble(settings::kBeamsBandFillAlpha,
                      static_cast<double>(cfg.beams.bandFillAlpha)));
  cfg.beams.stubWidthOfBeam = static_cast<float>(
      model.getDouble(settings::kBeamsStubWidthOfBeam,
                      static_cast<double>(cfg.beams.stubWidthOfBeam)));
  cfg.beams.stubMinOfLine = static_cast<float>(
      model.getDouble(settings::kBeamsStubMinOfLine,
                      static_cast<double>(cfg.beams.stubMinOfLine)));
  cfg.beams.marginKerf        = static_cast<float>(model.getDouble(
      settings::kBeamsMarginKerf, static_cast<double>(cfg.beams.marginKerf)));
  cfg.beams.bypassDepthPerDoc = static_cast<float>(
      model.getDouble(settings::kBeamsBypassDepthPerDoc,
                      static_cast<double>(cfg.beams.bypassDepthPerDoc)));
  cfg.beams.bypassDepthLimit = static_cast<float>(
      model.getDouble(settings::kBeamsBypassDepthLimit,
                      static_cast<double>(cfg.beams.bypassDepthLimit)));
  cfg.beams.loomBundlingEnabled = model.getBool(
      settings::kBeamsLoomBundlingEnabled, cfg.beams.loomBundlingEnabled);
  cfg.beams.loomAlpha      = static_cast<float>(model.getDouble(
      settings::kBeamsLoomAlpha, static_cast<double>(cfg.beams.loomAlpha)));
  cfg.beams.loomHoverAlpha = static_cast<float>(
      model.getDouble(settings::kBeamsLoomHoverAlpha,
                      static_cast<double>(cfg.beams.loomHoverAlpha)));
  cfg.beams.zFightJitterAmplitude = static_cast<float>(
      model.getDouble(settings::kBeamsZFightJitterAmplitude,
                      static_cast<double>(cfg.beams.zFightJitterAmplitude)));
  cfg.beams.activeZBoost = static_cast<float>(
      model.getDouble(settings::kBeamsActiveZBoost,
                      static_cast<double>(cfg.beams.activeZBoost)));

  cfg.zigzag.cellHorizontalPaddingPx = static_cast<float>(
      model.getDouble(settings::kZigzagCellHorizontalPaddingPx,
                      static_cast<double>(cfg.zigzag.cellHorizontalPaddingPx)));
  cfg.zigzag.cellVerticalPaddingPx = static_cast<float>(
      model.getDouble(settings::kZigzagCellVerticalPaddingPx,
                      static_cast<double>(cfg.zigzag.cellVerticalPaddingPx)));
  cfg.zigzag.cellBandGapPx = static_cast<float>(
      model.getDouble(settings::kZigzagCellBandGapPx,
                      static_cast<double>(cfg.zigzag.cellBandGapPx)));
  cfg.zigzag.contentMaxWidthPx = static_cast<float>(
      model.getDouble(settings::kZigzagContentMaxWidthPx,
                      static_cast<double>(cfg.zigzag.contentMaxWidthPx)));
  cfg.zigzag.topologyMaxWidthPx = static_cast<float>(
      model.getDouble(settings::kZigzagTopologyMaxWidthPx,
                      static_cast<double>(cfg.zigzag.topologyMaxWidthPx)));
  cfg.zigzag.rankClearancePx = static_cast<float>(
      model.getDouble(settings::kZigzagRankClearancePx,
                      static_cast<double>(cfg.zigzag.rankClearancePx)));
  cfg.zigzag.hudHorizontalPaddingPx = static_cast<float>(
      model.getDouble(settings::kZigzagHudHorizontalPaddingPx,
                      static_cast<double>(cfg.zigzag.hudHorizontalPaddingPx)));
  cfg.zigzag.hudVerticalPaddingPx = static_cast<float>(
      model.getDouble(settings::kZigzagHudVerticalPaddingPx,
                      static_cast<double>(cfg.zigzag.hudVerticalPaddingPx)));
  cfg.zigzag.hudColumnGapPx = static_cast<float>(
      model.getDouble(settings::kZigzagHudColumnGapPx,
                      static_cast<double>(cfg.zigzag.hudColumnGapPx)));
  cfg.zigzag.connectionBeamWidthPx = static_cast<float>(
      model.getDouble(settings::kZigzagConnectionBeamWidthPx,
                      static_cast<double>(cfg.zigzag.connectionBeamWidthPx)));
  cfg.zigzag.minReadableTextPx = static_cast<float>(
      model.getDouble(settings::kZigzagMinReadableTextPx,
                      static_cast<double>(cfg.zigzag.minReadableTextPx)));

  cfg.bridge = BridgeRuntimeConfig::fromSystemDocs(store);

  return cfg;
}

namespace {
gleditor::RadialConfig createDefaultRadialConfig() {
  auto makeAction = [](std::string id, std::string label, std::string icon,
                       std::string action) {
    gleditor::RadialAction a;
    a.id     = std::move(id);
    a.label  = std::move(label);
    a.desc   = a.label;
    a.icon   = std::move(icon);
    a.action = std::move(action);
    return a;
  };

  gleditor::RadialConfig cfg;
  cfg.radius      = 130.0F;
  cfg.innerRadius = 42.0F;

  auto alignAction =
      makeAction("group:align", "Align", "=", "subwheel:alignment");
  alignAction.desc       = "Alignment Sub-Menu";
  alignAction.subActions = {
      makeAction("align:left", "Left", "|<", "align:left"),
      makeAction("align:centre", "Centre", "><", "align:centre"),
      makeAction("align:right", "Right", ">|", "align:right"),
      makeAction("align:justify", "Justify", "|=", "align:justify"),
  };

  // Entries naming a keymap action run it, so a menu and a key reach the
  // same command and neither can drift from the other.
  auto fileAction = makeAction("group:file", "File", "+", "subwheel:file");
  fileAction.desc = "Documents and session";
  fileAction.subActions = {
      makeAction("run:std:xuzz/new_doc", "New xanadoc", "+",
                 "run:std:xuzz/new_doc"),
      makeAction("run:std:xuzz/new_slice", "New slice", "#",
                 "run:std:xuzz/new_slice"),
      makeAction("run:std:xuzz/walks", "Walks", "W", "run:std:xuzz/walks"),
      makeAction("run:std:xuzz/open_doc", "Open", "O", "run:std:xuzz/open_doc"),
      makeAction("run:std:xuzz/close", "Close document", "×",
                 "run:std:xuzz/close"),
      makeAction("run:std:xuzz/quit", "Save and quit", "Q",
                 "run:std:xuzz/quit"),
  };

  cfg.actions = {
      std::move(fileAction),
      makeAction("format:bold", "Bold", "B", "format:bold"),
      makeAction("format:italic", "Italic", "I", "format:italic"),
      makeAction("format:underline", "Underline", "U", "format:underline"),
      makeAction("format:superscript", "Superscript", "X²",
                 "format:superscript"),
      makeAction("format:subscript", "Subscript", "X₂", "format:subscript"),
      std::move(alignAction),
      makeAction("op:pagebreak", "Page Break", "--", "op:pagebreak"),
      makeAction("op:transclude", "Transclude", "[]", "op:transclude"),
      makeAction("info:author", "Author", "@", "info:author"),
  };
  return cfg;
}
} // namespace

UIConfig::UIConfig() : radialMenu(createDefaultRadialConfig()) {}

UIConfig UIConfig::fromStore(const Store &store) {
  UIConfig cfg;
  if (store.opCount() == 0 || !store.homeCell()) {
    return cfg;
  }
  const auto model    = SystemStoreModel::fromStore(store);
  const auto positive = [&model](std::string_view key, float fallback) {
    const auto value =
        static_cast<float>(model.getDouble(key, double{fallback}));
    return std::isfinite(value) && value > 0 ? value : fallback;
  };
  cfg.uiScale       = positive(settings::kUiScale, cfg.uiScale);
  cfg.uiFontScale   = positive(settings::kUiFontScale, cfg.uiFontScale);
  const auto margin = static_cast<float>(model.getDouble(
      settings::kUiSafeMarginShare, double{cfg.uiSafeMarginShare}));
  if (std::isfinite(margin) && margin >= 0 && margin <= .5F)
    cfg.uiSafeMarginShare = margin;
  cfg.uiTheme.type.minFontPx =
      positive(settings::kUiMinFontPx, cfg.uiTheme.type.minFontPx);
  cfg.uiTheme.type.minTouchPx =
      positive(settings::kUiMinTouchPx, cfg.uiTheme.type.minTouchPx);
  for (std::size_t i = 0; i < gleditor::ui::kFontRoleCount; ++i) {
    const auto role = static_cast<gleditor::ui::FontRole>(i);
    auto &font      = cfg.uiTheme.fonts[i];
    const auto family =
        model.getString(settings::uiFontFamilyKey(role), font.family);
    if (family.find_first_not_of(" \t\r\n") != std::string::npos)
      font.family = family;
    font.points = positive(settings::uiFontPointsKey(role), font.points);
  }
  cfg.tabBarVisible =
      model.getBool(settings::kTabBarVisible, cfg.tabBarVisible);
  cfg.statusBarVisible =
      model.getBool(settings::kStatusBarVisible, cfg.statusBarVisible);
  cfg.hypertimeMapVisible =
      model.getBool(settings::kHypertimeMapVisible, cfg.hypertimeMapVisible);
  cfg.notificationPosition   = model.getString(settings::kNotificationPosition,
                                               cfg.notificationPosition);
  cfg.notificationDurationMs = static_cast<std::uint32_t>(
      model.getInt64(settings::kNotificationDurationMs,
                     static_cast<std::int64_t>(cfg.notificationDurationMs)));
  cfg.radialMenu.radius      = static_cast<float>(model.getDouble(
      settings::kRadialMenuRadius, static_cast<double>(cfg.radialMenu.radius)));
  cfg.radialMenu.innerRadius = static_cast<float>(
      model.getDouble(settings::kRadialMenuInnerRadius,
                      static_cast<double>(cfg.radialMenu.innerRadius)));

  const auto panelLength = [&model](std::string_view name, float fallback) {
    const auto value =
        static_cast<float>(model.getDouble(name, double{fallback}));
    return std::isfinite(value) && value > 0.0F ? value : fallback;
  };
  const auto panelShare = [&panelLength](std::string_view name,
                                         float fallback) {
    return std::clamp(panelLength(name, fallback), 0.1F, 1.0F);
  };
  cfg.pouchPanel.widthPx =
      panelLength(settings::kPouchPanelWidthPx, cfg.pouchPanel.widthPx);
  cfg.pouchPanel.maxWidthShare  = panelShare(settings::kPouchPanelMaxWidthShare,
                                             cfg.pouchPanel.maxWidthShare);
  cfg.pouchPanel.maxHeightShare = panelShare(
      settings::kPouchPanelMaxHeightShare, cfg.pouchPanel.maxHeightShare);
  cfg.storePanel.widthPx =
      panelLength(settings::kStorePanelWidthPx, cfg.storePanel.widthPx);
  cfg.storePanel.maxWidthShare  = panelShare(settings::kStorePanelMaxWidthShare,
                                             cfg.storePanel.maxWidthShare);
  cfg.storePanel.maxHeightShare = panelShare(
      settings::kStorePanelMaxHeightShare, cfg.storePanel.maxHeightShare);

  cfg.satelloidCard.widthPx =
      panelLength(settings::kSatelloidCardWidthPx, cfg.satelloidCard.widthPx);
  cfg.satelloidCard.heightPx =
      panelLength(settings::kSatelloidCardHeightPx, cfg.satelloidCard.heightPx);
  cfg.satelloidCard.maxWidthShare = panelShare(
      settings::kSatelloidCardMaxWidthShare, cfg.satelloidCard.maxWidthShare);
  cfg.satelloidCard.maxHeightShare = panelShare(
      settings::kSatelloidCardMaxHeightShare, cfg.satelloidCard.maxHeightShare);
  cfg.satelloidCard.maxLines = static_cast<std::uint16_t>(
      std::clamp<std::int64_t>(model.getInt64(settings::kSatelloidCardMaxLines,
                                              cfg.satelloidCard.maxLines),
                               1, 10));
  const auto tetherNumber = [&](std::string_view name, float fallback,
                                float low, float high) {
    const auto value = static_cast<float>(model.getDouble(name, fallback));
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
  };
  cfg.tether.rootWidthPx = tetherNumber(settings::kTetherRootWidth,
                                        cfg.tether.rootWidthPx, 1.F, 24.F);
  cfg.tether.tipWidthPx  = tetherNumber(settings::kTetherTipWidth,
                                        cfg.tether.tipWidthPx, 0.5F, 24.F);
  cfg.tether.sagPx =
      tetherNumber(settings::kTetherSag, cfg.tether.sagPx, 0.F, 200.F);
  cfg.tether.sagShare =
      tetherNumber(settings::kTetherSagShare, cfg.tether.sagShare, 0.F, 0.5F);
  cfg.tether.pointerRadiusPx = tetherNumber(
      settings::kTetherPointerRadius, cfg.tether.pointerRadiusPx, 3.F, 24.F);
  cfg.tether.pointerGapPx    = tetherNumber(settings::kTetherPointerGap,
                                            cfg.tether.pointerGapPx, 1.F, 24.F);
  cfg.tether.texturePeriodPx = tetherNumber(
      settings::kTetherTexturePeriod, cfg.tether.texturePeriodPx, 4.F, 128.F);
  cfg.tether.textureStrength = tetherNumber(
      settings::kTetherTextureStrength, cfg.tether.textureStrength, 0.F, 0.5F);
  cfg.tether.tipWidthPx =
      std::min(cfg.tether.tipWidthPx, cfg.tether.rootWidthPx);
  cfg.tether.colour = static_cast<std::uint32_t>(
      model.getInt64(settings::kTetherColour, cfg.tether.colour));
  cfg.tether.reducedMotion =
      model.getBool(settings::kTetherReducedMotion, false);
  cfg.tetherCard.widthPx =
      panelLength(settings::kTetherCardWidthPx, cfg.tetherCard.widthPx);
  cfg.tetherCard.heightPx =
      panelLength(settings::kTetherCardHeightPx, cfg.tetherCard.heightPx);
  cfg.tetherCard.maxWidthShare  = panelShare(settings::kTetherCardMaxWidthShare,
                                             cfg.tetherCard.maxWidthShare);
  cfg.tetherCard.maxHeightShare = panelShare(
      settings::kTetherCardMaxHeightShare, cfg.tetherCard.maxHeightShare);
  cfg.tetherCard.maxLines = static_cast<std::uint16_t>(std::clamp<std::int64_t>(
      model.getInt64(settings::kTetherCardMaxLines, cfg.tetherCard.maxLines), 1,
      10));
  cfg.hullCard.widthPx =
      panelLength(settings::kHullCardWidthPx, cfg.hullCard.widthPx);
  cfg.hullCard.heightPx =
      panelLength(settings::kHullCardHeightPx, cfg.hullCard.heightPx);
  cfg.hullCard.maxWidthShare =
      panelShare(settings::kHullCardMaxWidthShare, cfg.hullCard.maxWidthShare);
  cfg.hullCard.maxHeightShare = panelShare(settings::kHullCardMaxHeightShare,
                                           cfg.hullCard.maxHeightShare);
  cfg.hullCard.maxLines = static_cast<std::uint16_t>(std::clamp<std::int64_t>(
      model.getInt64(settings::kHullCardMaxLines, cfg.hullCard.maxLines), 1,
      10));

  cfg.quotationModal.widthPx =
      panelLength(settings::kQuotationModalWidthPx, cfg.quotationModal.widthPx);
  cfg.quotationModal.heightPx = panelLength(settings::kQuotationModalHeightPx,
                                            cfg.quotationModal.heightPx);
  cfg.quotationModal.maxWidthShare = panelShare(
      settings::kQuotationModalMaxWidthShare, cfg.quotationModal.maxWidthShare);
  cfg.quotationModal.maxHeightShare =
      panelShare(settings::kQuotationModalMaxHeightShare,
                 cfg.quotationModal.maxHeightShare);
  cfg.evidenceModal.widthPx =
      panelLength(settings::kEvidenceModalWidthPx, cfg.evidenceModal.widthPx);
  cfg.evidenceModal.heightPx =
      panelLength(settings::kEvidenceModalHeightPx, cfg.evidenceModal.heightPx);
  cfg.evidenceModal.maxWidthShare = panelShare(
      settings::kEvidenceModalMaxWidthShare, cfg.evidenceModal.maxWidthShare);
  cfg.evidenceModal.maxHeightShare = panelShare(
      settings::kEvidenceModalMaxHeightShare, cfg.evidenceModal.maxHeightShare);
  cfg.telescopeModal.widthPx =
      panelLength(settings::kTelescopeModalWidthPx, cfg.telescopeModal.widthPx);
  cfg.telescopeModal.heightPx = panelLength(settings::kTelescopeModalHeightPx,
                                            cfg.telescopeModal.heightPx);
  cfg.telescopeModal.maxWidthShare = panelShare(
      settings::kTelescopeModalMaxWidthShare, cfg.telescopeModal.maxWidthShare);
  cfg.telescopeModal.maxHeightShare =
      panelShare(settings::kTelescopeModalMaxHeightShare,
                 cfg.telescopeModal.maxHeightShare);
  cfg.hypertimeModal.widthPx =
      panelLength(settings::kHypertimeModalWidthPx, cfg.hypertimeModal.widthPx);
  cfg.hypertimeModal.heightPx = panelLength(settings::kHypertimeModalHeightPx,
                                            cfg.hypertimeModal.heightPx);
  cfg.hypertimeModal.maxWidthShare = panelShare(
      settings::kHypertimeModalMaxWidthShare, cfg.hypertimeModal.maxWidthShare);
  cfg.hypertimeModal.maxHeightShare =
      panelShare(settings::kHypertimeModalMaxHeightShare,
                 cfg.hypertimeModal.maxHeightShare);

  auto &overview = cfg.overview;
  overview.visible =
      model.getBool(settings::kOverviewVisible, overview.visible);
  const auto overviewLength = [&model](std::string_view name, float &into) {
    into = static_cast<float>(model.getDouble(name, double{into}));
  };
  const auto overviewColour = [&model](std::string_view name,
                                       std::uint32_t &into) {
    into = static_cast<std::uint32_t>(model.getInt64(name, std::int64_t{into}));
  };
  overviewLength(settings::kOverviewWidthPx, overview.widthPx);
  overviewLength(settings::kOverviewHeightPx, overview.heightPx);
  overviewLength(settings::kOverviewLeftPx, overview.leftPx);
  overviewLength(settings::kOverviewBottomPx, overview.bottomPx);
  overviewColour(settings::kOverviewBackgroundColour,
                 overview.backgroundColour);
  overviewColour(settings::kOverviewPageColour, overview.pageColour);
  overviewColour(settings::kOverviewViewportColour, overview.viewportColour);
  overviewColour(settings::kOverviewMarkColour, overview.markColour);

  auto &panel       = cfg.linkPanel;
  panel.font        = model.getString(settings::kLinkPanelFont, panel.font);
  const auto length = [&model](std::string_view name, float &into) {
    into = static_cast<float>(model.getDouble(name, double{into}));
  };
  const auto colour = [&model](std::string_view name, std::uint32_t &into) {
    into = static_cast<std::uint32_t>(model.getInt64(name, std::int64_t{into}));
  };
  panel.maxLines = static_cast<std::uint16_t>(std::clamp<std::int64_t>(
      model.getInt64(settings::kLinkPanelMaxLines, panel.maxLines), 1, 20));
  length(settings::kLinkPanelMaxWidthShare, panel.maxWidthShare);
  length(settings::kLinkPanelMaxHeightShare, panel.maxHeightShare);
  const auto defaults  = LinkPanelConfig{};
  panel.maxWidthShare  = std::isfinite(panel.maxWidthShare)
                             ? std::clamp(panel.maxWidthShare, 0.1F, 1.0F)
                             : defaults.maxWidthShare;
  panel.maxHeightShare = std::isfinite(panel.maxHeightShare)
                             ? std::clamp(panel.maxHeightShare, 0.1F, 1.0F)
                             : defaults.maxHeightShare;
  length(settings::kLinkPanelMarginPx, panel.marginPx);
  length(settings::kLinkPanelTopPx, panel.topPx);
  length(settings::kLinkPanelPaddingPx, panel.paddingPx);
  length(settings::kLinkPanelLineGapPx, panel.lineGapPx);
  colour(settings::kLinkPanelBackgroundColour, panel.backgroundColour);
  colour(settings::kLinkPanelTextColour, panel.textColour);
  colour(settings::kLinkPanelMutedColour, panel.mutedColour);
  colour(settings::kLinkPanelButtonColour, panel.buttonColour);
  length("linkPanel.dockMaxHeightShare", panel.dockMaxHeightShare);
  panel.dockMaxHeightShare =
      std::isfinite(panel.dockMaxHeightShare)
          ? std::clamp(panel.dockMaxHeightShare, .2F, .8F)
          : defaults.dockMaxHeightShare;
  length(settings::kLinkPanelChosenEdgeWidthPx, panel.chosenEdgeWidthPx);
  length(settings::kLinkPanelMemberEdgeWidthPx, panel.memberEdgeWidthPx);
  panel.chosenEdgeWidthPx =
      std::isfinite(panel.chosenEdgeWidthPx)
          ? std::clamp(panel.chosenEdgeWidthPx, 0.5F, 8.0F)
          : defaults.chosenEdgeWidthPx;
  panel.memberEdgeWidthPx =
      std::isfinite(panel.memberEdgeWidthPx)
          ? std::clamp(panel.memberEdgeWidthPx, 0.5F, 8.0F)
          : defaults.memberEdgeWidthPx;
  return cfg;
}

PouchConfig PouchConfig::fromStore(const Store &store) {
  PouchConfig cfg;
  if (store.opCount() == 0 || !store.homeCell()) {
    return cfg;
  }
  const auto model = SystemStoreModel::fromStore(store);
  for (const auto &s : model.settings()) {
    if (s.name.starts_with("zone.")) {
      DropZoneSpec spec;
      spec.id    = s.name.substr(5);
      spec.cell  = s.nameCell;
      spec.label = s.value.asString(0, spec.id);
      if (s.value.elements.size() > 1) {
        spec.auraColor = static_cast<std::uint32_t>(s.value.asInt64(1));
      }
      if (s.value.elements.size() > 2) {
        spec.heightWeight = static_cast<float>(s.value.asDouble(2, 1.0));
      }
      cfg.zones.push_back(std::move(spec));
    }
  }
  if (cfg.zones.empty()) {
    cfg.zones = {
        DropZoneSpec{.id           = "to_link_left",
                     .label        = "To Link (Left)",
                     .auraColor    = 0x06B6D4FFU,
                     .heightWeight = 1.0F},
        DropZoneSpec{.id           = "to_link_right",
                     .label        = "To Link (Right)",
                     .auraColor    = 0xEC4899FFU,
                     .heightWeight = 1.0F},
        DropZoneSpec{.id           = "notes",
                     .label        = "Notes",
                     .auraColor    = 0xEAB308FFU,
                     .heightWeight = 1.0F},
        DropZoneSpec{.id           = "scratch",
                     .label        = "Scratch",
                     .auraColor    = 0x10B981FFU,
                     .heightWeight = 1.0F},
    };
  }
  return cfg;
}

MicroversionId addPouchZone(Store &store,
                            const std::optional<MicroversionId> parent,
                            const DropZoneSpec &spec,
                            std::optional<zigzag::CellRef> *const cellOut) {
  auto cur = parent.value_or(store.primaryCurrentVersion());
  SettingSpec sspec{
      .name    = "zone." + spec.id,
      .notes   = spec.label + " drop zone",
      .schemas = {{.expectedTypes = {"string", "integer", "float"},
                   .defaultValues = {spec.label,
                                     static_cast<std::int64_t>(spec.auraColor),
                                     static_cast<double>(spec.heightWeight)}}},
  };
  cur = ensureSetting(store, cur, sspec);
  if (cellOut != nullptr) {
    const auto m       = store.rebuildManifold(cur);
    const auto &reader = static_cast<const SpanReader &>(store);
    const auto varsDim = m.dimensionNamed(kDimVars, reader);
    if (varsDim) {
      if (const auto c =
              cellNamed(zigzag::rankAfter(m, m.home().value(), *varsDim), m,
                        sspec.name, reader)) {
        *cellOut = *c;
      }
    }
  }
  return cur;
}

} // namespace xanadu
