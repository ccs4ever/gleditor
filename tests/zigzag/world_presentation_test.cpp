#include "../lib/mocks/world_device.hpp"
#include "common/ui/slice/zigzag_commands.hpp"
#include "common/ui/slice/zigzag_visualizer.hpp"
#include "common/ui/xanadoc/kinetic_tether_overlay.hpp"
#include "common/ui/xanadoc/satelloid.hpp"
#include "common/ui/xanadoc/wireframe_hull.hpp"
#include "common/ui/xanadoc/world_card_presentation.hpp"
#include <gleditor/app.hpp>
#include <gleditor/render_state.hpp>
#include <gleditor/text/diagnostics.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <gtest/gtest.h>
#include <stdexcept>

namespace {
using namespace gleditor::ui;
const std::string full = "A long multilingual label 世界 مرحبا "
                         "👨‍👩‍👧‍👦 with an identifying suffix";
void contained(Rect child, Rect parent) {
  EXPECT_GE(child.left, parent.left - .01F);
  EXPECT_GE(child.bottom, parent.bottom - .01F);
  EXPECT_LE(child.left + child.width, parent.left + parent.width + .01F);
  EXPECT_LE(child.bottom + child.height, parent.bottom + parent.height + .01F);
}
void fitted(const WidgetScene &scene) {
  for (const auto &box : scene.layout.boxes) {
    contained(box.contentRect, box.rect);
    contained(box.rect, scene.layout.bounds);
    if (box.parentId)
      contained(box.rect, scene.layout.find(*box.parentId)->rect);
    if (const auto *visual = scene.find(box.id)) {
      EXPECT_LE(visual->fitted.widthPx, box.contentRect.width + .01F);
      EXPECT_LE(visual->fitted.heightPx, box.contentRect.height + .01F);
    }
  }
}
TEST(WorldPresentationTest,
     CardsFitTheViewportFontMatrixAndDoNotCoverDropPixels) {
  for (const auto size : {Size{640, 480}, Size{1280, 800}, Size{2560, 1440}})
    for (float scale : {.8F, 1.F, 1.5F, 2.F})
      for (const auto *family :
           {"Sans", "Serif", "Monospace", "Noto Sans CJK JP"}) {
        UiMetrics metrics{.fontScale    = scale,
                          .screenWidth  = static_cast<int>(size.width),
                          .screenHeight = static_cast<int>(size.height)};
        Theme theme;
        for (auto &font : theme.fonts) font.family = family;
        for (const xanadu::WorldCardConfig config :
             {xanadu::WorldCardConfig{}, xanadu::WorldCardConfig{190, 88},
              xanadu::WorldCardConfig{260, 46}}) {
          xanadu::world_cards::Card card;
          card.configure(metrics, theme, config, {});
          card.content(full, full, full);
          card.prepare();
          fitted(*card.panel.snapshot());
          const auto safe = metrics.pixelSafeArea();
          for (const auto pointer :
               {glm::vec2(1, 1), glm::vec2(size.width - 1, size.height - 1),
                glm::vec2(size.width * .5F, size.height * .5F)}) {
            const auto box = xanadu::world_cards::awayFromPointer(
                card.presentation.size, pointer, metrics, 8);
            contained(box, safe);
            EXPECT_FALSE((pointer.x >= box.left &&
                          pointer.x <= box.left + box.width &&
                          pointer.y >= box.bottom &&
                          pointer.y <= box.bottom + box.height));
          }
        }
      }
}
namespace {
zigzag::CellID focusedCell(const zigzag::ZigzagVisualizer &viz) {
  const auto focus = viz.focusCellId();
  if (!focus) {
    throw std::logic_error("test requires a focused cell");
  }
  return *focus;
}
} // namespace
TEST(WorldPresentationTest, TelemetryAndBlueprintRetainGeometryAndFullNames) {
  WorldRecordingDevice device;
  RenderState state(&device);
  glm::mat4 projection =
      glm::ortho(-320.F, 320.F, -240.F, 240.F, -100.F, 100.F);
  ch::Timeline timeline;
  gleditor::FrameContext ctx{
      .state          = state,
      .viewProjection = projection,
      .screenWidth    = 640,
      .screenHeight   = 480,
      .timeline       = timeline,
      .metrics        = {.screenWidth = 640, .screenHeight = 480}};
  xanadu::WireframeHullOverlay hull({});
  hull.deviceReady(device, {});
  hull.setTelemetry("download", full, "Downloading (3/12 dependencies)", .25F);
  hull.drawFrame(ctx);
  ASSERT_EQ(hull.snapshots().size(), 1U);
  fitted(*hull.snapshots().front());
  gleditor::a11y::Tree tree;
  gleditor::a11y::Builder builder(tree, 16);
  hull.describe(builder);
  auto node = tree.find(builder.id(1));
  ASSERT_TRUE(node);
  EXPECT_EQ(node->label, full);
  EXPECT_EQ(node->description, "Downloading (3/12 dependencies)");
  device.uploads = 0;
  gleditor::text::ShapingStatsScope capture;
  for (unsigned i = 0; i < 5; ++i) hull.drawFrame(ctx);
  EXPECT_EQ(device.uploads, 0U);
  EXPECT_EQ(capture.stats().harfbuzzCalls, 0U);
  hull.clearTelemetry("download");
  hull.drawFrame(ctx);
  EXPECT_TRUE(hull.snapshots().empty());
  xanadu::KineticTetherEngine engine;
  xanadu::KineticTetherOverlay tether(engine);
  tether.deviceReady(device, {});
  engine.startDrag({.previewText = full}, 320, 240);
  tether.drawFrame(ctx);
  ASSERT_EQ(tether.snapshots().size(), 1U);
  fitted(*tether.snapshots().front());
  gleditor::a11y::Tree blueprint;
  gleditor::a11y::Builder blueprintBuilder(blueprint, 17);
  tether.describe(blueprintBuilder);
  auto preview = blueprint.find(blueprintBuilder.id(1));
  ASSERT_TRUE(preview);
  EXPECT_EQ(preview->description, full);
  ASSERT_TRUE(preview->bounds);
  EXPECT_FALSE(preview->bounds->left <= 320 && preview->bounds->right >= 320 &&
               preview->bounds->top <= 240 && preview->bounds->bottom >= 240);
  device.uploads = 0;
  gleditor::text::ShapingStatsScope warm;
  tether.drawFrame(ctx);
  EXPECT_EQ(device.uploads, 0U);
  EXPECT_EQ(warm.stats().harfbuzzCalls, 0U);
}
TEST(WorldPresentationTest, ZigzagLabelsHaveLodWithoutChangingCellContent) {
  WorldRecordingDevice device;
  RenderState state(&device);
  zigzag::ZigzagVisualizer viz("");
  viz.setHasKeyboard(false);
  viz.setPresentationTransformResolver(
      [] { return std::optional{glm::mat4(1)}; });
  auto config              = xanadu::ZigzagPresentationConfig{};
  config.minReadableTextPx = 0;
  viz.setPresentationConfig(config);
  viz.deviceReady(device, {});
  glm::mat4 projection(1);
  ch::Timeline timeline;
  gleditor::FrameContext ctx{
      .state          = state,
      .viewProjection = projection,
      .screenWidth    = 640,
      .screenHeight   = 480,
      .timeline       = timeline,
      .metrics        = {.screenWidth = 640, .screenHeight = 480}};
  const auto operations = viz.operationCount();
  for (auto mode : {zigzag::ZigzagVisualizer::ViewMode::Topology,
                    zigzag::ZigzagVisualizer::ViewMode::CellContent}) {
    viz.setViewMode(mode);
    for (float zoom : {.25F, 1.F, 2.F}) {
      projection = glm::ortho(-320.F / zoom, 320.F / zoom, -240.F / zoom,
                              240.F / zoom, -1000.F, 1000.F);
      for (unsigned i = 0; i < 300; ++i) {
        state.beginPickScene();
        ctx.chrome = {};
        viz.drawFrame(ctx);
      }
      ASSERT_TRUE(viz.projectedCell(focusedCell(viz)));
      EXPECT_EQ(viz.visibleWorldLabelCount() > 0, zoom >= 1);
      device.uploads = 0;
      gleditor::text::ShapingStatsScope warm;
      for (unsigned i = 0; i < 5; ++i) {
        state.beginPickScene();
        ctx.chrome = {};
        viz.drawFrame(ctx);
      }
      EXPECT_EQ(warm.stats().harfbuzzCalls, 0U);
      EXPECT_EQ(warm.stats().layoutCalls, 0U);
      EXPECT_EQ(device.uploads, 0U);
      EXPECT_EQ(viz.operationCount(), operations);
      EXPECT_FALSE(state.overlayPickScene.overlays.empty());
    }
  }
  const auto beforeTypography = viz.accessibilityRevision();
  ctx.metrics.fontScale       = 1.5F;
  ctx.chrome                  = {};
  state.beginPickScene();
  viz.drawFrame(ctx);
  EXPECT_GT(viz.accessibilityRevision(), beforeTypography);
  zigzag::RenderStateCell rich{.id = 42, .text = full + "\n" + full};
  rich.decorated_ranges = {
      {0, static_cast<std::uint32_t>(full.size()),
       gleditor::decorationBit(gleditor::Decoration::Underline)}};
  const auto layout = viz.measureCellLayout(rich, true);
  // The card label is the first line; the cell content is unchanged.
  EXPECT_EQ(layout.value.visibleBytes, full.size());
  EXPECT_EQ(layout.value.lines, 1);
  EXPECT_EQ(rich.text, full + "\n" + full);
  EXPECT_TRUE(
      std::ranges::any_of(layout.value.shaping.glyphs, [](const auto &glyph) {
        return gleditor::hasDecoration(glyph.decorations,
                                       gleditor::Decoration::Underline);
      }));
  const auto previousFocus = focusedCell(viz);
  viz.setCellRadius(1);
  viz.navigateFocus("d.2", zigzag::DimVector::POS);
  viz.navigateFocus("d.3", zigzag::DimVector::POS);
  ASSERT_NE(focusedCell(viz), previousFocus);
  for (unsigned i = 0; i < 300; ++i) {
    ctx.chrome = {};
    state.beginPickScene();
    viz.drawFrame(ctx);
  }
  EXPECT_FALSE(viz.projectedCell(previousFocus));
  EXPECT_EQ(viz.operationCount(), operations);
}
TEST(WorldPresentationTest,
     SatelloidPicksAndAccessibilityUseStableFullCardIdentity) {
  WorldRecordingDevice device;
  RenderState state(&device);
  glm::mat4 projection =
      glm::ortho(-320.F, 320.F, -240.F, 240.F, -1000.F, 1000.F);
  ch::Timeline timeline;
  gleditor::FrameContext ctx{
      .state          = state,
      .viewProjection = projection,
      .screenWidth    = 640,
      .screenHeight   = 480,
      .timeline       = timeline,
      .metrics        = {.screenWidth = 640, .screenHeight = 480}};
  xanadu::SatelloidOverlay sat({});
  sat.deviceReady(device, {});
  xanadu::CellSatelloid card;
  card.cellRef      = 42;
  card.text         = full;
  card.dimName      = "d.long_dimension_with_identifying_suffix";
  card.alpha        = 1;
  card.active       = true;
  card.neighborhood = {
      {42, full, {0, 0}, 0}, {43, full, {1, 0}, 1}, {44, full, {0, 1}, 1}};
  sat.setSatelloid(card);
  unsigned navigations = 0;
  sat.setNavigationCallback([&](zigzag::CellRef cell, bool) {
    EXPECT_EQ(cell, 42U);
    ++navigations;
  });
  state.beginPickScene();
  sat.drawFrame(ctx);
  ASSERT_EQ(sat.snapshots().size(), 1U);
  fitted(*sat.snapshots().front());
  ASSERT_NE(sat.snapshots().front()->find(100), nullptr);
  EXPECT_FALSE(
      sat.snapshots().front()->find(100)->fitted.shaping.glyphs.empty());
  ASSERT_FALSE(device.drawn.empty());
  auto tag    = render::unpackPickingTag(device.identities.front(),
                                         device.drawn.front().paper & 65535U, 0);
  tag.kind    = render::tagKindOverlay;
  auto widget = render::resolveOverlayWidget(state.overlayPickScene, tag);
  ASSERT_TRUE(widget);
  gleditor::a11y::Tree tree;
  gleditor::a11y::Builder builder(tree, 16);
  sat.describe(builder);
  auto node = tree.find(builder.id(*widget));
  ASSERT_TRUE(node);
  EXPECT_NE(node->description.find(full), std::string::npos);
  ASSERT_TRUE(node->bounds);
  EXPECT_TRUE(sat.picked({.tag = tag, .overlayWidgetId = widget}, state));
  EXPECT_EQ(navigations, 1U);
  EXPECT_TRUE(sat.performAction(builder.id(*widget),
                                gleditor::a11y::Action::Click, {}));
  state.beginPickScene();
  sat.drawFrame(ctx);
  EXPECT_EQ(navigations, 2U);
  EXPECT_TRUE(sat.performAction(builder.id(*widget),
                                gleditor::a11y::Action::Click, {}));
  sat.setEndpointPreviewVisible(false);
  state.beginPickScene();
  sat.drawFrame(ctx);
  EXPECT_TRUE(sat.snapshots().empty());
  EXPECT_FALSE(sat.performAction(builder.id(*widget),
                                 gleditor::a11y::Action::Click, {}));
  EXPECT_FALSE(sat.picked({.tag = tag, .overlayWidgetId = widget}, state));
  EXPECT_EQ(navigations, 2U);
  sat.setEndpointPreviewVisible(true);
  state.beginPickScene();
  sat.drawFrame(ctx);
  EXPECT_EQ(sat.snapshots().size(), 1U);
  EXPECT_EQ(navigations, 2U);
  sat.clear();
  EXPECT_TRUE(sat.snapshots().empty());
  EXPECT_TRUE(sat.picked({.tag = tag, .overlayWidgetId = widget}, state));
  EXPECT_EQ(navigations, 2U);
}

TEST(WorldPresentationTest,
     CommandsRunOnTheConfiguredOwnerBeforeMutatingTheSlice) {
  auto viz = std::make_shared<zigzag::ZigzagVisualizer>("");
  gleditor::CommandTable commands;
  std::vector<std::function<void()>> queued;
  zigzag::registerZigzagCommands(
      commands, viz, {.dispatch = [&](std::function<void()> action) {
        queued.push_back(std::move(action));
      }});
  const auto before = viz->operationCount();
  EXPECT_TRUE(commands.run(xanadu::settings::kKeymapInsertCellXPos));
  EXPECT_EQ(viz->operationCount(), before);
  ASSERT_EQ(queued.size(), 1U);
  queued.front()();
  EXPECT_GT(viz->operationCount(), before);
}

} // namespace

// The slice alone has no page to anchor its scale to; a narrow window or a
// large font used to leave every card under the legibility floor, so each was
// drawn as a blank box. The slice is scaled until a line of card text is
// readable, so the cards it does show always carry their label.
TEST(WorldPresentationTest, NoCardIsBlankInANarrowSliceOnlyWindow) {
  for (const int width : {480, 640, 800}) {
    for (const float fontScale : {1.F, 2.F}) {
      WorldRecordingDevice device;
      RenderState state(&device);
      zigzag::ZigzagVisualizer viz("");
      viz.setHasKeyboard(false);
      viz.deviceReady(device, {});
      constexpr int height  = 600;
      const float half      = Doc::pixelsToWorld;
      const auto projection = glm::ortho(
          -0.5F * width * half, 0.5F * width * half, -0.5F * height * half,
          0.5F * height * half, -1000.F, 1000.F);
      ch::Timeline timeline;
      gleditor::FrameContext ctx{.state          = state,
                                 .viewProjection = projection,
                                 .screenWidth    = width,
                                 .screenHeight   = height,
                                 .timeline       = timeline,
                                 .metrics        = {.fontScale    = fontScale,
                                                    .screenWidth  = width,
                                                    .screenHeight = height}};
      for (unsigned i = 0; i < 30; ++i) {
        state.beginPickScene();
        ctx.chrome = {};
        viz.drawFrame(ctx);
      }
      const auto focus = focusedCell(viz);
      ASSERT_TRUE(viz.projectedCell(focus)) << width << " x" << fontScale;
      EXPECT_TRUE(viz.labelVisible(focus)) << width << " x" << fontScale;
      EXPECT_GT(viz.visibleWorldLabelCount(), 0U);
    }
  }
}

// Cards of the slice alone stay out of the bars along the window's edges and
// the minimap: a card that would not fit is left out, never half under one.
TEST(WorldPresentationTest, SliceCardsStayClearOfChromeAndTheMinimap) {
  for (const int width : {480, 640, 800, 1400}) {
    for (const float fontScale : {1.F, 1.5F}) {
      WorldRecordingDevice device;
      RenderState state(&device);
      zigzag::ZigzagVisualizer viz("");
      viz.setHasKeyboard(false);
      constexpr int height = 700;
      const float minimapW = std::min(220.F, width * 0.35F);
      const gleditor::ui::Rect minimap{16.F, 48.F, minimapW, 160.F};
      viz.setKeepClearResolver([minimap](const gleditor::ui::UiMetrics &) {
        return std::vector{minimap};
      });
      viz.deviceReady(device, {});
      const float half      = Doc::pixelsToWorld;
      const auto projection = glm::ortho(
          -0.5F * width * half, 0.5F * width * half, -0.5F * height * half,
          0.5F * height * half, -1000.F, 1000.F);
      ch::Timeline timeline;
      const gleditor::ScreenInsets bars{.top = 158.F, .bottom = 40.F};
      gleditor::FrameContext ctx{.state          = state,
                                 .viewProjection = projection,
                                 .screenWidth    = width,
                                 .screenHeight   = height,
                                 .timeline       = timeline,
                                 .settledChrome  = bars,
                                 .metrics        = {.fontScale    = fontScale,
                                                    .screenWidth  = width,
                                                    .screenHeight = height}};
      for (unsigned i = 0; i < 40; ++i) {
        state.beginPickScene();
        ctx.chrome = {};
        viz.drawFrame(ctx);
      }
      const auto drawn = viz.drawnCardBounds();
      EXPECT_FALSE(drawn.empty()) << width << " x" << fontScale;
      for (const auto &card : drawn) {
        EXPECT_GE(card.bottom, bars.bottom - .5F) << width;
        EXPECT_LE(card.bottom + card.height, height - bars.top + .5F) << width;
        EXPECT_GE(card.left, -.5F);
        EXPECT_LE(card.left + card.width, width + .5F);
        const bool overlaps = card.left < minimap.left + minimap.width &&
                              minimap.left < card.left + card.width &&
                              card.bottom < minimap.bottom + minimap.height &&
                              minimap.bottom < card.bottom + card.height;
        EXPECT_FALSE(overlaps) << width << " x" << fontScale;
      }
      ASSERT_TRUE(viz.projectedCell(focusedCell(viz)));
    }
  }
}
