/**
 * @file zigzag_visualizer.hpp
 * @brief Xanadu ZigZag multi-dimensional visualizer and navigator on gleditor.
 */
#ifndef ZIGZAG_VISUALIZER_HPP
#define ZIGZAG_VISUALIZER_HPP

#include "common/ui/slice/unified_transclusion_engine.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/link_layout.hpp"
#include "common/xanadu/quoted_structure.hpp"
#include "common/xanadu/settings_outline.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/zigzag/manifold.hpp"
#include "common/xanadu/zigzag/presentation_surface.hpp"
#include "common/xanadu/zigzag/xanadu_projector.hpp"
#include "common/xanadu/zigzag/zzcore.hpp"
#include "common/xanadu/zigzag/zzstructure.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/vector_float3.hpp>

#include <gleditor/a11y/tree.hpp>
#include <gleditor/beams.hpp>
#include <gleditor/canvas.hpp>
#include <gleditor/frame_contributor.hpp>
#include <gleditor/image_cache.hpp>
#include <gleditor/layout_box.hpp>
#include <gleditor/pick_observer.hpp>
#include <gleditor/renderer.hpp>
#include <gleditor/text/shaping_cache.hpp>
#include <gleditor/ui/focus_manager.hpp>
#include <gleditor/ui/world_panel.hpp>

namespace zigzag {

struct RenderStateCell {
  CellID id{};
  std::string text;
  std::string type;
  std::string mime_type;
  std::string media_path;
  bool is_image{false};
  bool is_clone{false};
  CellID clone_master_id{0};
  bool is_quote{false};
  std::string quote_label;
  std::string quote_target;
  bool is_vocab{false};
  std::string vocab_target;

  glm::vec3 current_pos{0.0F, 0.0F, 0.0F};
  glm::vec3 target_pos{0.0F, 0.0F, 0.0F};

  float current_alpha{0.0F};
  float target_alpha{1.0F};

  glm::vec3 base_color{0.7F, 0.7F, 0.75F};
  std::vector<gleditor::DecoratedRange> decorated_ranges;
  std::vector<gleditor::BlockStyleRange> block_styles;
  /// Holds part of the selected link, so its border is drawn in the host's
  /// highlight colour.
  bool link_highlighted{false};
};

/// Measured presentation geometry shared by drawing, rank layout, and bridge
/// anchors. It is cached per visible cell and refreshed only when presentation
/// content or mode changes, never once per frame.
struct CellLayoutMetrics {
  float width{};
  float height{};
  float labelWidthLimit{};
  float titleTop{};
  float labelTop{};
  float badgeTop{};
  float labelLineHeight{};
  float horizontalPadding{};
  std::string idText;
  std::string badgeText;
  gleditor::text::FittedText value, title, badge;
};

struct DimensionVisual {
  glm::vec3 color{0.7F, 0.7F, 0.75F};
  float spacing{2.0F};
  std::string label;
};

struct SceneVisual {
  glm::vec3 background{0.05F, 0.05F, 0.07F};
  glm::vec3 focus_color{0.956F, 0.773F, 0.259F};
  float focus_scale{1.4F};
  float cell_radius{0.35F};
  float layout_speed{12.0F};
  float alpha_speed{8.0F};
  float border_thickness{2.0F};
  int neighborhood_radius{3};
};

class ZigzagVisualizer : public gleditor::FrameContributor,
                         public gleditor::PickObserver,
                         public gleditor::a11y::Source,
                         public gleditor::ui::FocusScope,
                         public xanadu::ZigzagPresentationSurface {
public:
  void cancel() override {
    keyPressed(gleditor::Key::Escape, gleditor::KeyMods::None);
  }

  bool keyPressed(const gleditor::ui::KeyEvent &event) override {
    return keyPressed(event.key, event.mods);
  }

  [[nodiscard]] bool usesGpuPointerPicking() const override { return true; }
  bool pointerPick(const render::PickingResult &pick,
                   RenderState &state) override {
    return picked(pick, state);
  }

  explicit ZigzagVisualizer(
      std::string aFontName,
      std::shared_ptr<xanadu::UserPermascroll> userPermascroll = {});
  ~ZigzagVisualizer() override;

  ZigzagVisualizer(const ZigzagVisualizer &)            = delete;
  ZigzagVisualizer &operator=(const ZigzagVisualizer &) = delete;
  ZigzagVisualizer(ZigzagVisualizer &&)                 = delete;
  ZigzagVisualizer &operator=(ZigzagVisualizer &&)      = delete;

  // -- gleditor::FrameContributor -------------------------------------------
  void deviceReady(render::RenderDevice &device,
                   const render::PipelineDesc &documentPipeline) override;
  void drawFrame(gleditor::FrameContext &ctx) override;
  [[nodiscard]] bool busy() const override;

  // -- gleditor::PickObserver -----------------------------------------------
  [[nodiscard]] bool picked(const render::PickingResult &pick,
                            RenderState &state) override;

  // -- gleditor::a11y::Source -----------------------------------------------
  void describe(gleditor::a11y::Builder &into) override;
  [[nodiscard]] std::uint64_t accessibilityRevision() const override {
    // Both only grow, so the sum moves whenever either does.
    return revision_ + projectionRevision_ + keyboardMoves_.load();
  }
  bool performAction(std::uint64_t nodeId, gleditor::a11y::Action action,
                     std::string_view value) override;

  // -- gleditor::ui::FocusScope
  // -------------------------------------------------
  [[nodiscard]] bool active() const override;
  bool keyPressed(gleditor::Key key, gleditor::KeyMods mods);
  void textTyped(std::string_view utf8) override;
  [[nodiscard]] std::optional<gleditor::InputArea> textArea() const override;

  // -- ZigZag Actions -------------------------------------------------------
  void adoptDocument(
      ZzStructureDocument &&doc, std::string sourcePath,
      const std::unordered_map<CellID, XanaduProjectionProvenance> *origins =
          nullptr);
  void populateFallbackStructure();

  void adoptXanaduStore(const xanadu::Store &store,
                        const std::vector<xanadu::MicroversionId> &versions);
  void bindXanaduStore(xanadu::Store &store,
                       const xanadu::MicroversionId &version);
  void
  reloadStoreVersion(const xanadu::MicroversionId &version,
                     std::optional<zigzag::CellRef> newFocus = std::nullopt);
  ZigzagVisualizer *setOnOpenQuoteBuilder(std::function<void()> cb) {
    onOpenQuoteBuilder_ = std::move(cb);
    return this;
  }
  void adoptXanaduDocs(const std::vector<XanaduDocInput> &docs,
                       const std::vector<xanadu::Link> &links = {});
  [[nodiscard]] ZzRasterResult
  rasterize(const DimID &primaryDim   = "d.doc",
            const DimID &secondaryDim = "d.transclude") const;
  [[nodiscard]] xanadu::LinkPackage
  exportAsLinkPackage(const xanadu::MutableKeys &keys,
                      const std::string &salt = "zigzag_slice",
                      std::int64_t sequence   = 1) const;

  void navigateFocus(const DimID &dimension, DimVector dir = DimVector::POS);
  void navigateFocus(const DimID &dimension, bool positive) {
    navigateFocus(dimension, positive ? DimVector::POS : DimVector::NEG);
  }
  void navigateFocusTo(CellID id);
  std::function<void()> accessibilityActivated;

  void swapDimensions(int axis1, int axis2);
  void cycleDimensions(bool forward = true);

  /// Identity of the persistent store whose cells this view is drawing.
  [[nodiscard]] std::string documentId() const;
  [[nodiscard]] std::string documentVersion() const;

  // -- Multi-View Modes (Cell Content View vs. Topology View) ---------------
  enum class ViewMode : std::uint8_t {
    CellContent =
        0, ///< Dynamic sizing, full content, close XYZ spring alignment
    Topology =
        1, ///< Partial/abbreviated content, fixed-size cells on rigid lattice
  };

  ZigzagVisualizer *setViewMode(ViewMode mode);
  [[nodiscard]] ViewMode viewMode() const { return view_mode_; }
  ZigzagVisualizer *toggleViewMode();

  /// Xuzz may hide the slice without unbinding its store or losing focus.
  ZigzagVisualizer *setPresentationVisible(bool visible);
  [[nodiscard]] bool presentationVisible() const noexcept {
    return presentation_visible_;
  }

  // -- Dimension Bundles ---------------------------------------------------
  using DimensionBundle = zigzag::DimensionBundle;

  ZigzagVisualizer *setDimensionBundle(DimensionBundle bundle);
  ZigzagVisualizer *cycleDimensionBundle(bool forward = true);
  [[nodiscard]] DimensionBundle dimensionBundle() const noexcept {
    return dimension_bundle_;
  }
  static std::string dimensionBundleName(DimensionBundle bundle) {
    return zigzag::dimensionBundleName(bundle);
  }
  static ViewAxisBinding dimensionBundleAxes(DimensionBundle bundle) {
    return zigzag::dimensionBundleAxes(bundle);
  }

  // -- Vortex Runtime & UI Integration --------------------------------------
  ZigzagVisualizer *attachVortexHost(std::shared_ptr<vortex::VortexHost> host);
  [[nodiscard]] std::shared_ptr<vortex::VortexHost> vortexHost() noexcept;
  ZigzagVisualizer *ensureVortexHost();
  bool dispatchAction(std::string_view actionName);
  /// A routine with its arguments as separate values, as a keymap binding
  /// stores them; `view` takes the three axis names.
  bool dispatchCall(std::string_view routine,
                    std::span<const std::string> args);

  // -- Opcode & Library Palette HUD -----------------------------------------
  ZigzagVisualizer *togglePalette();
  ZigzagVisualizer *setPaletteVisible(bool visible);
  [[nodiscard]] bool isPaletteVisible() const noexcept {
    return paletteVisible_;
  }
  ZigzagVisualizer *paletteNext();
  ZigzagVisualizer *palettePrev();
  bool paletteCloneSelectedToFocus();
  bool paletteTranslateVQL(std::string_view query = {});
  ZigzagVisualizer *setPaletteFilter(std::string filter);
  ZigzagVisualizer *paletteInputText(std::string_view text);
  ZigzagVisualizer *paletteBackspace();
  [[nodiscard]] const std::string &paletteFilter() const noexcept {
    return paletteFilter_;
  }
  [[nodiscard]] std::size_t paletteSelectedIndex() const noexcept {
    return paletteSelectedIndex_;
  }
  [[nodiscard]] std::vector<std::string> paletteItems() const;

  // -- VQL Translation & Active Chain Attachment ----------------------------
  /**
   * @brief Translates a VQL query into Vortex opcodes (using VQLCompiler) and
   *        attaches the resulting opcode graph to the current focus cell along
   *        the designated dimension.
   *
   * @param vqlQuery The VQL query text (e.g. "/d.1/d.2" or "let $x := /d.1
   * return $x").
   * @param attachDim The dimension along which to link the entry opcode
   * (defaults to "d.spin").
   * @param spawnCursor Whether to spawn an execution cursor on the entry
   * opcode.
   * @return true if compilation, promotion, and attachment succeeded.
   */
  bool translateVQLAndAttachToFocus(std::string_view vqlQuery,
                                    std::string_view attachDim = "d.spin",
                                    bool spawnCursor           = false);

  /// Validates and compiles a VQL query string, returning compilation metadata
  /// and disassembly.
  [[nodiscard]] xanadu::vql::CompilationResult
  compileVQL(std::string_view vqlQuery) const;

  /// The version of the store the slice shown was folded at; zero for none.
  [[nodiscard]] xanadu::MicroversionId sliceHead() const {
    return engine_ ? engine_->head() : xanadu::MicroversionId{};
  }

  // -- Key hints ------------------------------------------------------------
  /**
   * @brief The hint line along the bottom, built by the host from the
   *        bindings it actually has: @p here while ZigZag has the keyboard,
   *        @p elsewhere while another pane does.
   */
  ZigzagVisualizer *setKeyHints(std::string here, std::string elsewhere);
  /// The chord that cycles the view's axes, named in the focus bar.
  ZigzagVisualizer *setAxesKeyHint(std::string chord);
  /// The dimensions the focused cell links along: the ones on the view's axes
  /// first, in X, Y, Z order, then the rest by name.
  [[nodiscard]] std::vector<std::string> focusDimensionNames() const;
  /// Whether ZigZag has the keyboard; always, in a program with no other
  /// pane.
  ZigzagVisualizer *setHasKeyboard(bool has) noexcept {
    // Counted rather than folded into revision_, which the render thread
    // owns: this is called from the event thread.
    if (keyboardHere_.exchange(has) != has) {
      ++keyboardMoves_;
    }
    return this;
  }

  // -- Naming and linking cells from the keyboard ---------------------------
  /**
   * @brief Start editing the focused cell's text in place.
   *
   * Takes the keyboard (active()) until Return commits the text through
   * updateFocusCellText() or Escape drops it. The home cell and d.dims keep
   * their names, as updateFocusCellText() already insists.
   */
  ZigzagVisualizer *beginCellEdit();
  [[nodiscard]] bool isCellEditing() const noexcept { return cellEditing_; }
  [[nodiscard]] const std::string &cellEditText() const noexcept {
    return cellEditText_;
  }
  /// Remember the focused cell as the far end of the next link.
  ZigzagVisualizer *markFocus() noexcept;
  [[nodiscard]] std::optional<CellID> markedCell() const noexcept {
    return markedCell_;
  }
  /**
   * @brief Link the focused cell to the marked one along the active X
   *        dimension, then forget the mark.
   * @return false with nothing marked, the mark on the focus itself, or a
   *         link linkFocusAlong() refuses.
   */
  bool linkMarkedAlongX(bool positive);

  // -- VQL Command Omnibar --------------------------------------------------
  ZigzagVisualizer *toggleCommandBar();
  ZigzagVisualizer *setCommandBarVisible(bool visible);
  [[nodiscard]] bool isCommandBarVisible() const noexcept {
    return commandBarVisible_;
  }
  ZigzagVisualizer *commandBarInputChar(char ch);
  ZigzagVisualizer *commandBarInputText(std::string_view text);
  ZigzagVisualizer *commandBarBackspace();
  ZigzagVisualizer *commandBarClear();
  ZigzagVisualizer *setCommandBarText(std::string text);
  [[nodiscard]] const std::string &commandBarText() const noexcept {
    return commandBarText_;
  }
  [[nodiscard]] const std::string &commandBarFeedback() const noexcept {
    return commandBarFeedback_;
  }
  [[nodiscard]] bool commandBarFeedbackIsError() const noexcept {
    return commandBarFeedbackIsError_;
  }

  /// Evaluates the contents of the Command Omnibar according to parsed intent:
  /// - starts with '/' or '##' -> quick path navigation
  /// - starts with ':macro'    -> macro definition & persistence
  /// - script/weave expression -> execute and promote/navigate
  bool executeCommandBar();

  /// Quick path navigation relative to focus (e.g. "/d.1/d.2", "/-d.2[0]")
  bool navigateVQL(std::string_view pathExpr);

  /// One-time script execution
  vortex::VortexHost::ScriptResult executeVQLScript(std::string_view script);

  /// Execute a VPL expression via VortexHost
  vortex::VortexHost::ScriptResult executeVPL(std::string_view expr);

  /// Execute a logic goal query via VortexHost
  std::vector<vortex::LogicSolution> executeLogicQuery(std::string_view query);

  /// Define and persist a named macro into the sovereign keymap store
  bool defineMacro(std::string_view name, std::string_view vqlExpr,
                   std::string_view keyBinding = {});

  /// Apply one validated system-slice snapshot between frames. The store is
  /// never consulted while drawing.
  ZigzagVisualizer *
  setPresentationConfig(xanadu::ZigzagPresentationConfig config);
  [[nodiscard]] const xanadu::ZigzagPresentationConfig &
  presentationConfig() const noexcept {
    return presentation_config_;
  }

  // -- Dual-Continuum Harmonic Depth Tiering --------------------------------
  ZigzagVisualizer *setDepthTier(float baseDepthZ,
                                 float opacityMultiplier = 1.0F);
  [[nodiscard]] float depthTier() const noexcept { return depth_tier_; }
  [[nodiscard]] float depthTierOpacity() const noexcept {
    return depth_tier_opacity_;
  }

  /// Place this presentation beside its host document without changing the
  /// manifold's intrinsic neighbourhood coordinates.
  ZigzagVisualizer *setPresentationOrigin(glm::vec3 origin);
  /// Resolve the exact host-page transform once per frame. A null result keeps
  /// the surface hidden while its host page has not been built yet.
  using PresentationTransformResolver =
      std::function<std::optional<glm::mat4>()>;
  ZigzagVisualizer *
  setPresentationTransformResolver(PresentationTransformResolver resolver) {
    presentationTransformResolver_ = std::move(resolver);
    return this;
  }
  using PresentationOriginResolver = std::function<std::optional<glm::vec3>()>;
  ZigzagVisualizer *
  setPresentationOriginResolver(PresentationOriginResolver resolver) {
    presentationOriginResolver_ = std::move(resolver);
    return this;
  }
  /// Screen rectangles (pixels, origin bottom left) other things occupy, such
  /// as the minimap. The slice alone draws no card across one.
  using KeepClearResolver = std::function<std::vector<gleditor::ui::Rect>(
      const gleditor::ui::UiMetrics &)>;
  ZigzagVisualizer *setKeepClearResolver(KeepClearResolver resolver) {
    keepClearResolver_ = std::move(resolver);
    return this;
  }
  [[nodiscard]] glm::vec3 presentationOrigin() const noexcept {
    return presentation_origin_;
  }

  // -- In-App Interactive Cell & Dimension Editing --------------------------
  CellID createCell(const std::string &text = "",
                    const std::string &role = "text");
  bool insertConnectedCell(const std::string &text, const DimID &dimension,
                           DimVector dir = DimVector::POS);
  bool insertConnectedTransclusion(std::span<const xanadu::PrimediaSpan> spans);
  bool insertConnectedCell(const std::string &text, const DimID &dimension,
                           bool positive) {
    return insertConnectedCell(text, dimension,
                               positive ? DimVector::POS : DimVector::NEG);
  }
  bool linkFocusAlong(const DimID &dimension, CellID targetId,
                      DimVector dir = DimVector::POS);
  bool linkFocusAlong(const DimID &dimension, CellID targetId, bool positive) {
    return linkFocusAlong(dimension, targetId,
                          positive ? DimVector::POS : DimVector::NEG);
  }
  bool unlinkFocusAlong(const DimID &dimension, DimVector dir = DimVector::POS);
  bool unlinkFocusAlong(const DimID &dimension, bool positive) {
    return unlinkFocusAlong(dimension,
                            positive ? DimVector::POS : DimVector::NEG);
  }
  bool deleteFocusCell();
  ZigzagVisualizer *updateFocusCellText(const std::string &text);

  /// A host that owns the document's write path when there is no
  /// engine_ (an adopted projection). Set by a lens surface: the hook
  /// receives (focused cell id, new text) and returns whether it was
  /// accepted; a false return means the edit silently no-ops as it
  /// does today. Nullopt disables the hook -- the store path applies.
  ZigzagVisualizer *
  setOnExternalCellEdit(std::function<bool(CellID, std::string_view)> hook) {
    onExternalCellEdit_ = std::move(hook);
    return this;
  }
  bool saveStore(const std::string &filePath = {}) const;

  /// The two id spaces an adopted document lives across: the document
  /// names cells in the producer's space (a projection arena's refs, an
  /// xanadu doc's pre-mint ids), and adoptDocument's slice mints them
  /// into a store's op-index space. Focus, picking and visible_cells_
  /// all speak the minted space; a surface that projects the document
  /// needs both directions to translate a focused minted id back to
  /// the projected id its session knows.
  [[nodiscard]] std::optional<CellID> adoptedProjectedId(CellID minted) const {
    const auto it = adoptedMintedToProjected_.find(minted);
    return it == adoptedMintedToProjected_.end()
               ? std::nullopt
               : std::optional<CellID>{it->second};
  }
  [[nodiscard]] std::optional<CellID> adoptedMintedId(CellID projected) const {
    const auto it = adoptedProjectedToMinted_.find(projected);
    return it == adoptedProjectedToMinted_.end()
               ? std::nullopt
               : std::optional<CellID>{it->second};
  }

  [[nodiscard]] bool isProtected(CellRef id) const;

  /// The cell that is dimension @p name, or noCell -- **without minting one.**
  ///
  /// Not UnifiedTransclusionEngine::dimensionFor(), which mints a dimension it
  /// cannot find. Reading, navigating and drawing must never record an
  /// operation: "only a user-generated update persists; navigation never does"
  /// (design R8), and drawing a frame is less than navigation. Minting belongs
  /// to the verbs a person invokes -- inserting a cell, making a link.
  [[nodiscard]] std::optional<DimensionQuery>
  dimensionRef(const DimID &name) const;
  [[nodiscard]] std::optional<CellID> focusCellId() const {
    return accursed_cell_focus_;
  }
  [[nodiscard]] std::optional<xanadu::CellAnchor>
  cellAnchor(CellRef cell) const override;
  /// Show a chosen link occurrence outside the focused neighborhood without
  /// changing the reader's cell focus or recording a visit.
  ZigzagVisualizer *setPreviewCell(std::optional<CellRef> cell);

  // -- Embedded presentation surface ---------------------------------------
  [[nodiscard]] const Manifold &manifold() const noexcept override {
    return engine_->manifold();
  }
  [[nodiscard]] std::optional<CellRef> focusCell() const noexcept override {
    if (!accursed_cell_focus_ ||
        *accursed_cell_focus_ > std::numeric_limits<CellRef>::max()) {
      return std::nullopt;
    }
    return static_cast<CellRef>(*accursed_cell_focus_);
  }
  void focusCell(const std::optional<CellRef> cell) override {
    if (cell) {
      navigateFocusTo(static_cast<CellID>(*cell));
    } else {
      accursed_cell_focus_.reset();
      cellEditing_ = false;
      rebuildActiveViewTopology();
      invalidateAccessibility();
    }
  }
  void activateCell(CellRef cell) override;
  void setCellActivationCallback(
      xanadu::ZigzagPresentationSurface::CellActivationCallback callback)
      override {
    cellActivationCallback_ = std::move(callback);
  }
  ZigzagVisualizer *
  setExternInspector(std::function<std::string(CellRef)> inspector) {
    externInspector_ = std::move(inspector);
    invalidateAccessibility();
    return this;
  }
  [[nodiscard]] int cellRadius() const noexcept override {
    return scene_.neighborhood_radius;
  }
  void setCellRadius(int radius) noexcept override;

  [[nodiscard]] bool isCellLocked(CellRef cell) const noexcept override {
    return engine_ ? engine_->isCellLocked(cell) : false;
  }
  [[nodiscard]] std::optional<xanadu::TranscopyrightDescriptor>
  cellRoyalty(CellRef cell) const noexcept override {
    return engine_ ? engine_->cellRoyalty(cell) : std::nullopt;
  }
  bool unlockCell(CellRef cell) override;
  [[nodiscard]] std::optional<glm::vec3> focusCentre() const override {
    // The focused card always settles at the presentation's origin, on the
    // current depth tier; see rebuildActiveViewTopology().
    return glm::vec3(presentation_transform_ *
                     glm::vec4(0.0F, 0.0F, depth_tier_, 1.0F));
  }
  /**
   * @brief The enlargement that brings a line of card text drawn
   *        @p lineOnScreenPx tall up to @p wantedPx: never below 1, in quarter
   *        steps so a zoom re-lays the cards a few times rather than every
   *        frame.
   */
  [[nodiscard]] static float readableScaleFor(float lineOnScreenPx,
                                              float wantedPx) noexcept;
  /// The factor the embedded presentation is currently enlarged by.
  [[nodiscard]] float readableScale() const noexcept { return readable_scale_; }
  void setCellHighlights(std::vector<xanadu::CellHighlight> highlights,
                         std::uint32_t borderColour) override;

  [[nodiscard]] std::uint64_t bridgeRevision() const noexcept override {
    return revision_;
  }
  using AuthoredCommitHandler =
      UnifiedTransclusionEngine::AuthoredCommitHandler;
  ZigzagVisualizer *setAuthoredCommitHandler(AuthoredCommitHandler handler) {
    authoredCommitHandler_ = std::move(handler);
    if (engine_) engine_->setAuthoredCommitHandler(authoredCommitHandler_);
    return this;
  }

  /// Synchronize an authored descendant without rebinding a historical view
  /// or moving the focus, axes, or camera.
  bool advanceEditingHead(const xanadu::MicroversionId &parent,
                          const xanadu::MicroversionId &head);

  void setBridgeInvalidationCallback(
      xanadu::ZigzagPresentationSurface::InvalidationCallback callback)
      override {
    bridgeInvalidationCallback_ = std::move(callback);
  }
  [[nodiscard]] gleditor::FrameContributor *
  frameContributor() noexcept override {
    return this;
  }
  [[nodiscard]] gleditor::PickObserver *pickObserver() noexcept override {
    return this;
  }
  [[nodiscard]] gleditor::a11y::Source *
  accessibilitySource() noexcept override {
    return this;
  }

  /// How many operations this slice has recorded. The document's size in
  /// hypertime, and what a test watches to catch an edit that records more
  /// operations than it changed anything with -- a spool is append-only, so a
  /// dead operation is permanent.
  [[nodiscard]] std::size_t operationCount() const;
  [[nodiscard]] const std::string &structureName() const {
    return structure_name_;
  }
  [[nodiscard]] const ViewAxisBinding &currentView() const {
    return current_view_;
  }
  [[nodiscard]] ZzStructureDocument document() const;

  [[nodiscard]] UnifiedTransclusionEngine *engine() const noexcept {
    return engine_.get();
  }
  [[nodiscard]] xanadu::Store *store() const noexcept { return store_; }
  [[nodiscard]] const std::unordered_map<CellID, RenderStateCell> &
  visibleCells() const noexcept {
    return visible_cells_;
  }

  struct CellInfo {
    CellRef id{0};
    std::string text;
    std::string role;
    std::string mime_type;
    std::string media_path;
    bool is_image{false};
    bool is_clone{false};
    CellRef clone_master_id{0};
    bool is_quote{false};
    std::string quote_label;
    std::string quote_target;
    bool is_vocab{false};
    std::string vocab_target;
  };

  [[nodiscard]] CellInfo inspectCell(CellRef id) const;
  [[nodiscard]] std::string cellBadge(CellRef id, std::string_view role) const;
  [[nodiscard]] DimensionVisual dimensionVisual(const DimID &dimension) const;
  [[nodiscard]] CellLayoutMetrics measureCellLayout(const RenderStateCell &cell,
                                                    bool isFocus) const;
  [[nodiscard]] const CellLayoutMetrics &
  cellLayout(CellID id, const RenderStateCell &cell, bool isFocus) const;

private:
  void rebuildActiveViewTopology();
  void applyView(const std::string &dimX, const std::string &dimY,
                 const std::string &dimZ);
  void updateCellPositions(float deltaTime);
  void invalidateAccessibility() {
    ++revision_;
    if (bridgeInvalidationCallback_) {
      bridgeInvalidationCallback_(revision_);
    }
  }

  void refreshTypography(const gleditor::FrameContext &);
  void describeCellBounds(gleditor::a11y::Node &, CellRef) const;

public:
  /// Whether @p cell's label is drawn at the present scale.
  [[nodiscard]] bool labelVisible(CellRef cell) const;
  [[nodiscard]] gleditor::text::ShapingCache::Stats worldShapingStats() const {
    return shaping_.stats();
  }
  [[nodiscard]] std::optional<gleditor::ui::ProjectedPlane>
  projectedCell(CellRef cell) const;
  [[nodiscard]] std::size_t visibleWorldLabelCount() const;
  /// Screen bounds of every card drawn, for the slice alone as for any view.
  [[nodiscard]] std::vector<gleditor::ui::Rect> drawnCardBounds() const;

private:
  void refreshCellLayouts();
  /// Point the view at the dimensions the home cell links along when it
  /// links along neither of the current two; see bindXanaduStore().
  void fitViewToHome();

  std::string fontName_;
  std::uint64_t revision_{1};
  /// The host's selected-link marks, folded into each cell's decorations
  /// when the view is rebuilt rather than per frame.
  /// Enlarge the embedded presentation, when its text would draw below
  /// minReadableTextPx, and fold that into presentation_transform_.
  void applyReadableScale(const gleditor::FrameContext &ctx, bool onPage);
  /// Factor the embedded presentation is enlarged by so its text meets
  /// minReadableTextPx on screen, in quarter steps so a zoom re-lays the
  /// cards a few times rather than every frame. Kept out of the host's
  /// transform so anchors and picking see the same scale the cards draw at.
  float readable_scale_{1.0F};
  /// One line of card text, in layout pixels, measured once per canvas.
  float card_line_px_{};
  std::vector<xanadu::CellHighlight> linkHighlights_;
  std::uint32_t linkHighlightBorder_{};
  xanadu::ZigzagPresentationSurface::InvalidationCallback
      bridgeInvalidationCallback_;
  AuthoredCommitHandler authoredCommitHandler_;

  std::string structure_name_;
  std::string current_slice_path_;
  std::unique_ptr<xanadu::Store> ownedStore_;
  std::shared_ptr<xanadu::UserPermascroll> userPermascroll_;
  xanadu::Store *store_{nullptr};
  std::unique_ptr<UnifiedTransclusionEngine> engine_;
  std::optional<CellID> accursed_cell_focus_;
  std::optional<CellRef> preview_cell_;
  ViewAxisBinding current_view_;
  /// The axes fitViewToHome chose, so a later rebind can tell them from a view
  /// that was saved with the slice.
  std::optional<ViewAxisBinding> autoView_;
  /// A person changed the axes -- by a key, a bundle, a command -- so no later
  /// binding of a store may choose them again.
  bool viewPicked_{false};

  SceneVisual scene_;
  ViewMode view_mode_{ViewMode::CellContent};
  bool presentation_visible_{true};
  glm::vec3 presentation_origin_{0.0F, 0.0F, 0.0F};
  glm::mat4 presentation_transform_{1.0F};
  PresentationTransformResolver presentationTransformResolver_;
  PresentationOriginResolver presentationOriginResolver_;
  KeepClearResolver keepClearResolver_;
  /// Where the slice alone may draw: the window less the chrome claimed along
  /// its edges, and the rectangles to keep clear. Empty when cards sit on a
  /// page instead.
  std::optional<gleditor::ui::Rect> clearArea_;
  std::vector<gleditor::ui::Rect> keepClear_;
  /// How far the slice alone is scrolled, in world units, to keep the
  /// focused card inside clearArea_.
  glm::vec2 pan_{0.0F, 0.0F};
  /// Whether a card projected to @p card (clipped to the window; @p widthPx by
  /// @p heightPx before clipping) lies wholly in clearArea_, over no
  /// keepClear_.
  [[nodiscard]] bool clearOfChrome(const gleditor::ui::Rect &card,
                                   float widthPx, float heightPx) const;
  float depth_tier_{0.0F};
  float depth_tier_opacity_{1.0F};
  xanadu::ZigzagPresentationConfig presentation_config_{};
  std::unordered_map<DimID, DimensionVisual> dimension_visuals_;

  std::unordered_map<CellID, RenderStateCell> visible_cells_;
  mutable std::unordered_map<CellID, CellLayoutMetrics> cell_layouts_;
  bool cell_layouts_dirty_{true};
  mutable gleditor::text::ShapingCache shaping_;
  gleditor::text::FontFacePtr valueFont_, captionFont_, hudFont_;
  gleditor::ui::UiMetrics uiMetrics_;
  gleditor::ui::Theme uiTheme_;
  bool typographyReady_{};
  std::string valueFontName_, captionFontName_, hudFontName_;
  std::uint64_t drawnModelRevision_{}, projectionRevision_{}, hudRevision_{};
  glm::mat4 projectedMatrix_{1};
  gleditor::ui::Size projectedViewport_;
  std::unordered_map<CellRef, gleditor::ui::ProjectedPlane> projectedCells_;
  std::unordered_map<CellRef, unsigned> labelMasks_;
  std::unordered_map<CellRef, std::uint64_t> accessibilityIds_;
  std::unordered_map<std::uint64_t, CellRef> accessibilityTargets_;
  std::string accessibilityDocument_;
  xanadu::MicroversionId accessibilityVersion_;
  bool worldMoving_{};
  std::uint32_t worldPickScope_{};
  std::uint64_t nextAccessibilityId_{10};
  /// The settings outline of the store, kept while the store is at the same
  /// version: a settings store is announced as nested groups with headings,
  /// not as one flat list of cells. The model owns what the outline points at.
  struct SettingsOutlineCache {
    std::string document;
    xanadu::MicroversionId version;
    std::shared_ptr<const xanadu::SystemStoreModel> model;
    std::vector<xanadu::SettingsOutlineGroup> groups;
  };
  std::optional<SettingsOutlineCache> settingsOutline_;
  /// Accessibility ids of the outline's groups, by dotted path, so a group
  /// keeps its id between frames.
  std::unordered_map<std::string, std::uint64_t> accessibilityGroupIds_;
  void refreshSettingsOutline();
  std::optional<gleditor::InputArea> hudInputArea_;
  gleditor::ui::UiMetrics hudMetrics_;
  std::string hudEditText_, hudCommandText_, hudFeedback_, hudPaletteFilter_;
  std::size_t hudPaletteSelected_{};
  std::uint64_t hudKeyboardMoves_{};
  bool hudPaletteVisible_{}, hudCommandVisible_{}, hudEditing_{};
  float hudTopClaim_{}, hudBottomClaim_{};

  std::chrono::steady_clock::time_point last_frame_time_;

  std::unique_ptr<gleditor::Canvas> worldCanvas_;
  std::unique_ptr<gleditor::Canvas> ancillaryCanvas_;
  std::unique_ptr<gleditor::Canvas> hudCanvas_;
  std::unique_ptr<gleditor::Beams> beams_;
  std::vector<std::pair<CellID, CellID>> drawnEdges_;
  std::unique_ptr<gleditor::ImageCache> imageCache_;
  std::unordered_map<CellRef, std::shared_ptr<const render::PickSemanticTarget>>
      pickTargets_;
  std::string pickTargetVersion_;
  std::unordered_map<CellRef, XanaduProjectionProvenance> sourceOrigins_;
  /// adoptDocument's slice map, both directions: the document's own
  /// cell ids <-> the store ids they minted into. Rebuilt per adoption.
  std::unordered_map<CellID, CellID> adoptedProjectedToMinted_;
  std::unordered_map<CellID, CellID> adoptedMintedToProjected_;

  DimensionBundle dimension_bundle_{DimensionBundle::Custom};
  std::shared_ptr<vortex::VortexHost> vortex_host_{nullptr};
  xanadu::ZigzagPresentationSurface::CellActivationCallback
      cellActivationCallback_;
  std::function<std::string(CellRef)> externInspector_;

  bool paletteVisible_{false};
  std::size_t paletteSelectedIndex_{0};
  std::string paletteFilter_;

  std::string keyHintsHere_;
  std::string axesKeyHint_;
  std::string keyHintsElsewhere_;
  std::atomic<bool> keyboardHere_{true};
  /// How often the keyboard changed pane: part of accessibilityRevision(),
  /// since which pane holds the accessibility focus follows it.
  std::atomic<std::uint64_t> keyboardMoves_{0};

  bool cellEditing_{false};
  /// The text starts selected, as a rename does: the first character typed
  /// replaces it, so a new cell's placeholder is not typed after.
  bool cellEditWhole_{false};
  std::string cellEditText_;
  std::optional<CellID> markedCell_;

  bool commandBarVisible_{false};
  /// Lens surface's write hook -- see setOnExternalCellEdit.
  std::function<bool(CellID, std::string_view)> onExternalCellEdit_;
  std::string commandBarText_;
  std::string commandBarFeedback_;
  bool commandBarFeedbackIsError_{false};
  std::function<void()> onOpenQuoteBuilder_;
};

} // namespace zigzag

#endif // ZIGZAG_VISUALIZER_HPP
