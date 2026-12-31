#ifndef GLEDITOR_STATE_H
#define GLEDITOR_STATE_H

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/ext/vector_float3.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gleditor/a11y/publisher.hpp>
#include <gleditor/draw_budget.hpp>
#include <gleditor/glyphcache/types.hpp>
#include <gleditor/render/diagnostics.hpp>
#include <gleditor/stdlib_compat.hpp>
#include <gleditor/ui/focus_manager.hpp>
#include <gleditor/ui/metrics.hpp>

struct RenderItem;
class Doc;

struct AppState {
  /// Shared state between main and renderer threads
  // set before the render thread starts, no need to synchronize
  std::string defaultFontName;
  // Theme snapshots can be replaced by live app configuration without
  // copying font descriptions on every frame.
  gleditor::compat::atomic_shared_ptr<const gleditor::ui::Theme> uiTheme{
      std::make_shared<const gleditor::ui::Theme>()};
  gleditor::compat::atomic_shared_ptr<const DocumentPalette> documentPalette{};
  std::atomic<float> contentScale{1.0F};
  std::atomic<float> uiScale{1.0F};
  std::atomic<float> fontScale{1.0F};
  std::atomic<float> uiSafeMarginShare{gleditor::ui::kSafeMarginShare};
  /**
   * @brief Whether "settled" should wait for RenderState::docs to be
   *        non-empty and fully loaded.
   *
   * True for xudu and the plain editor, where a document really is what the
   * program is waiting to load -- an empty doc list at startup genuinely
   * means "still loading". zigzag sets this false: it never populates
   * RenderState::docs at all (it draws CompactZZCell slices through its own
   * FrameContributor, not Doc pages), so the default left this permanently
   * true and --profile/--screenshot waited on a condition that could never
   * become false. zigzag's own loading state (slice fetches,
   * slice staging) is already reported correctly through its FrameContributor
   * ::busy(), which hasPendingWork() already checks regardless of this flag.
   */
  bool usesDocPages{true};
  /// When set, the first fully drawn frame is written here as a PPM and the
  /// path is cleared. Used to compare backends pixel for pixel.
  std::string screenshotPath;
  int recordFrames{0};
  int recordedFrames{0};
  std::string recordPrefix;
  /**
   * @brief One thing to do to the document once it has settled.
   *
   * The automation options are a script, carried out in the order they were
   * written on the command line rather than in categories. Order is the whole
   * point: "click here, type this, click there, type that" is a sequence, and
   * a run that did every click and then all the typing would be a different
   * test -- one that inserts everything at the last caret.
   *
   * Each step waits for the one before it. A click waits for its own picking
   * answer, and typing waits for the reflow it causes, so what the next step
   * sees is what the last one produced.
   */
  /**
   * @brief One input event a script makes, handled by the event loop exactly
   *        as the same event from the platform would be: the same modal
   *        first refusal, key table, mouse handlers and click and drag state.
   *
   * Decoded rather than an SDL_Event, so that SDL 2 and 3 share one path.
   */
  struct SyntheticInput {
    enum class Kind : std::uint8_t {
      KeyDown,
      Modifiers,
      Motion,
      ButtonDown,
      ButtonUp,
      Wheel,
      Text,
      FocusLost,
      Resize
    };
    Kind kind{};
    int x{}; ///< Pointer events: window pixels, top-down.
    int y{};
    int scancode{};        ///< KeyDown.
    std::uint32_t mods{};  ///< KeyDown: gleditor::Mod; Wheel: SDL key mods.
    std::uint8_t button{}; ///< ButtonDown and ButtonUp: 1 left, 3 right.
    std::uint32_t held{};  ///< Motion: the buttons held, as SDL's mask.
    float wheelX{};        ///< Wheel: horizontal delta.
    float wheelY{};        ///< Wheel: vertical delta.
    std::string text;
    std::optional<char32_t> codepoint;
  };

  struct AutomationStep {
    enum class Kind : std::uint8_t {
      Pick,               ///< Report what is at a pixel.
      Click,              ///< Place the caret at a pixel.
      ClickLabel,         ///< Click the unique actionable accessibility label.
      AwaitAccessibility, ///< Await a unique accessible label and optional
                          ///< value.
      Type,    ///< Insert text at the caret, or into whatever has the keyboard.
      Select,  ///< Select a byte range of the document the caret is in.
      Command, ///< Run a bound command by name.
      Press,   ///< A key a modal takes: tab, enter, escape and friends.
      Capture, ///< Write the frame drawn for this point in the script.
      CaptureLive, ///< Timed diagnostic capture without waiting for motion.
      DumpAccessibility, ///< Print the accessibility tree at this point.
      Input,             ///< Make one input event; see SyntheticInput.
      Wait,              ///< Let asynchronous work progress without input.
    };
    Kind kind{};
    int x{}; ///< Pick and click: the pixel.
    int y{};
    std::uint32_t from{}; ///< Select: document-global byte offsets.
    std::uint32_t to{};
    /// Type: UTF-8 to insert. Command: name. Capture: PPM path.
    std::string text;
    std::optional<std::string>
        expectedValue;        ///< AwaitAccessibility: exact value.
    gleditor::Key key{};      ///< Press: which key.
    gleditor::KeyMods mods{}; ///< Press: held with it.
    /// Type: decorations named by a "[comma,separated,names]" prefix on
    /// --type's value, stripped from text above. Zero -- the default, and
    /// every --type before this existed -- means plain text.
    gleditor::DecorationMask decorations{};
    SyntheticInput input{}; ///< Input: the event.
    std::chrono::milliseconds
        delay{}; ///< Wait: elapsed time before proceeding.
  };
  /// The script, in command line order. Written before the render thread
  /// starts and only read after.
  std::vector<AutomationStep> script;

  /// Script input waiting for the event loop, and how much of it has been
  /// handled: queueSynthetic() answers the count a step waits for.
  std::mutex syntheticGuard;
  std::deque<SyntheticInput> syntheticQueue;
  std::uint64_t syntheticQueued{};
  std::atomic<std::uint64_t> syntheticHandled;

  /// Queue @p input for the event loop; answers the syntheticHandled value
  /// at which it has been handled.
  std::uint64_t queueSynthetic(const SyntheticInput &input) {
    const std::scoped_lock locker(syntheticGuard);
    syntheticQueue.push_back(input);
    return ++syntheticQueued;
  }

  /// Whether the script asks for any picking report, which is what decides
  /// whether hovering is reported: a run that named pixels wants those and not
  /// a line per frame about the mouse.
  [[nodiscard]] bool scriptReportsPicks() const {
    return std::ranges::any_of(script, [](const AutomationStep &step) {
      return AutomationStep::Kind::Pick == step.kind;
    });
  }
  std::atomic_bool alive{true};
  /// Set when the render thread stops because of an error rather than because
  /// it was asked to. The process exit status follows it, so a renderer that
  /// dies is not reported as a successful run.
  std::atomic_bool renderFailed{false};
  /// Notifications to show as soon as the first frame can be drawn. Driver
  /// diagnostics are the reason the overlay exists, and they cannot be provoked
  /// on demand, so this is how the overlay is exercised and compared between
  /// backends. Written before the render thread starts and only read after.
  std::vector<std::pair<render::DiagnosticSeverity, std::string>>
      requestedToasts;
  bool profiling{};
  /// Report where the data files were found and quit, without opening a
  /// window. The one thing a package can be asked on a machine whose GL driver
  /// cannot give it a context -- and the thing packaging most often gets wrong.
  bool printAssetDir{};
  /**
   * @brief Screen pixels per layout pixel below which a page is drawn as one
   *        solid bar per line rather than one quad per glyph.
   *
   * A glyph of this font stands around twenty layout pixels tall, so this is
   * about three screen pixels of glyph -- well past the point where the shapes
   * carry any information and comfortably below the default view, which gives a
   * glyph roughly eight. Zero draws every visible page in full detail, which is
   * what makes the two paths comparable.
   */
  float coarseBelow{0.15F};
  /// Whether pages outside the view are skipped. Off draws every page of every
  /// document, which is how the culled frame is checked against the unculled
  /// one.
  bool cullPages{true};
  /// Frames to draw, and time, once the document has settled, before quitting.
  /// Zero disables the measurement. Only settled frames are counted: a frame
  /// drawn while pages are still being built is measuring the loader, not the
  /// renderer.
  std::size_t benchmarkFrames{};
  /// When set, a driver error ends the render thread instead of being shown as
  /// a notification. Automated runs want it: a frame rendered by a driver that
  /// was reporting errors proves nothing, however plausible it looks.
  bool strictDiagnostics{};
  /// Draw frames but do not show them. See RenderDevice::setPresentEnabled.
  bool noPresent{};
  std::atomic<std::chrono::duration<float>> frameTimeDelta;
  std::atomic_int mouseX;
  std::atomic_int mouseY;
  /// A coordinate pair copied under pointerPickMutex, when a press has
  /// occurred.
  struct PointerPosition {
    int x{}, y{};
    bool operator==(const PointerPosition &) const = default;
  };
  struct PendingPointerPick {
    int x{}, y{};
    std::uint8_t button{1};
    gleditor::ui::PointerPickTarget origin;
  };
  // A position and its originating opening must be transferred together.
  mutable std::mutex pointerPickMutex;
  std::optional<PointerPosition> lastClickPosition_;
  std::optional<PendingPointerPick> pendingClick, pendingDrag;
  void recordClickPosition(const int x, const int y) {
    const std::scoped_lock lock(pointerPickMutex);
    lastClickPosition_ = PointerPosition{x, y};
  }
  [[nodiscard]] std::optional<PointerPosition> lastClickPosition() const {
    const std::scoped_lock lock(pointerPickMutex);
    return lastClickPosition_;
  }
  void queuePointerPick(PendingPointerPick pick, bool drag = false) {
    const std::scoped_lock lock(pointerPickMutex);
    if (!drag) {
      lastClickPosition_ = PointerPosition{pick.x, pick.y};
    }
    (drag ? pendingDrag : pendingClick) = std::move(pick);
  }
  [[nodiscard]] std::optional<PendingPointerPick>
  takePointerPick(bool drag = false) {
    const std::scoped_lock lock(pointerPickMutex);
    return std::exchange(drag ? pendingDrag : pendingClick, std::nullopt);
  }
  void clearPointerPicks() {
    const std::scoped_lock lock(pointerPickMutex);
    pendingClick.reset();
    pendingDrag.reset();
  }
  /// Text typed since the render thread last drained it, in UTF-8. Guarded by
  /// its own mutex: SDL delivers it on the event thread and the edit is
  /// applied on the render thread.
  std::mutex typedMutex;
  std::string typedText;

  gleditor::ui::FocusManager focusManager;
  std::atomic<std::uint64_t> focusLossEpoch{0};

  /**
   * @brief What reports this program's user interface to the platform.
   *
   * Here rather than in the renderer or the application because both halves
   * need it: the render thread describes what is on screen, since that is
   * where the documents and the caret are, and the event thread does the
   * talking, since that is what owns the window. See a11y/publisher.hpp.
   *
   * Made before anything else so that whatever draws can register itself as it
   * is built; harmless until Application::run() opens the platform's end of
   * it, and harmless afterwards on a machine where nothing accessible is
   * running.
   */
  std::shared_ptr<gleditor::a11y::Publisher> accessibility = [this] {
    auto publisher =
        std::make_shared<gleditor::a11y::Publisher>("gleditor", "gleditor", "");
    publisher->setFocusManager(&focusManager);
    return publisher;
  }();

  /**
   * @brief Run a bound command by name, for a scripted run.
   *
   * Set by Application before the render thread starts. The commands live on
   * the event thread and every one of them queues its work, so calling one
   * from the render thread is the same as somebody pressing the key.
   */
  std::function<bool(const std::string &)> runCommand;

  /**
   * @brief Interceptor for mouse wheel events on the event thread.
   *
   * If set and returns true, consumes the mouse wheel event so the default
   * camera zoom/scroll is bypassed. Used by interactive modes like 3D
   * onion skinning to cycle documents.
   */
  std::function<bool(float wx, float wy, std::uint16_t mods)> wheelHandler;

  /**
   * @brief Interceptor for mouse button down events on the event thread.
   *
   * If set and returns true, consumes the mouse button down event.
   */
  std::function<bool(int mx, int my, std::uint8_t button)> mouseDownHandler;
  /**
   * @brief Whether typed text goes to the documents' caret right now.
   *
   * Unset means always. A program with a second pane that takes keys -- xuzz's
   * ZigZag -- answers false while that pane has the keyboard, so that a
   * letter bound to a command there is not also typed into the text.
   */
  std::function<bool()> documentTakesText;
  /**
   * @brief Asked on the render thread when a left press lands inside the
   *        selection, at byte @p offset of document @p docIndex and window
   *        pixel @p x, @p y: whether the program picks the selection up to
   *        drag it. False, or unset, starts a new selection there instead.
   */
  std::function<bool(std::uint32_t docIndex, std::uint32_t offset, int x,
                     int y)>
      pressOnSelection;

  /**
   * @brief Interceptor for mouse motion events on the event thread.
   *
   * If set and returns true, consumes the mouse motion event.
   */
  std::function<bool(int mx, int my, std::uint32_t buttons)> mouseMotionHandler;

  /**
   * @brief Interceptor for mouse button up events on the event thread.
   *
   * If set and returns true, consumes the mouse button up event.
   * Used for drag-and-drop completions.
   */
  std::function<bool(int mx, int my, std::uint8_t button)> mouseUpHandler;

  /**
   * @brief A --type step named decorations for the text it just inserted.
   *
   * Unset by default: plain gleditor has no concept of formatting a span of
   * a document, only xudu does. Set by xudu's Application before the render
   * thread starts, the same as runCommand, so this stays the one place a
   * base-library automation step reaches into an xudu-specific idea rather
   * than Doc or Renderer needing to know Store or Link exist.
   */
  std::function<void(Doc &doc, std::uint32_t at, std::uint32_t length,
                     gleditor::DecorationMask)>
      onDecoratedInsert;

  /**
   * @brief Native message boxes waiting to be shown.
   *
   * SDL's message box is modal and blocking and must be called from the thread
   * that created the window, which is the event thread -- and the things worth
   * saying this way happen on the render thread, where the store and the
   * documents are. So they are queued here and shown from there.
   *
   * For what really is a message and a choice. SDL has no text field, no list
   * and no widget of any kind, so anything that has to be filled in is drawn
   * in the window instead; see gleditor::Form.
   */
  struct PendingDialog {
    render::DiagnosticSeverity severity{render::DiagnosticSeverity::Error};
    std::string title;
    std::string message;
  };
  std::mutex dialogMutex;
  std::vector<PendingDialog> dialogs;

  /// Ask for one. Safe from any thread; shown within a frame or two.
  void showDialog(const render::DiagnosticSeverity severity, std::string title,
                  std::string message) {
    const std::scoped_lock locker(dialogMutex);
    dialogs.push_back(PendingDialog{.severity = severity,
                                    .title    = std::move(title),
                                    .message  = std::move(message)});
  }
  struct ViewPerspective : public std::mutex {
    int screenWidth  = 800;
    int screenHeight = 600;
    float fov        = 5.0;
    glm::vec3 pos{0.0F, 0.0F, 1000.0F};
    glm::vec3 front{0.0F, 0.0F, -1.0F};
    glm::vec3 upward{0.0F, 1.0F, 0.0F};
    float speed       = 60.0;
    ViewPerspective() = default;
    void resetPos() {
      pos    = glm::vec3(0.0F, 0.0F, 1000.0F);
      front  = glm::vec3(0.0F, 0.0F, -1.0F);
      upward = glm::vec3(0.0F, 1.0F, 0.0F);
    }
  } view;
  ///
};

using AppStateRef = std::shared_ptr<AppState>;

#endif // GLEDITOR_STATE_H
