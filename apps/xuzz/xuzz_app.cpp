/**
 * @file xuzz_app.cpp
 * @brief Sovereign application orchestrator unifying Xanadoc and Zigzag.
 */
#include "xuzz_app.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "config.h" // for GLEDITOR_VERSION, TOSTRING
#include <argparse/argparse.hpp>
#include <gleditor/app.hpp>
#include <gleditor/caret.hpp>
#include <gleditor/doc_switcher.hpp>
#include <gleditor/form.hpp>
#include <gleditor/media_widget.hpp>
#include <gleditor/paths.hpp>
#include <gleditor/radial_menu.hpp>
#include <gleditor/render_state.hpp>
#include <gleditor/renderer.hpp>
#include <gleditor/sdl_compat.hpp>
#include <gleditor/state.hpp>
#include <gleditor/ui/focus_manager.hpp>

#include "cli.hpp"
#include "view_coordinator.hpp"
#include "xuzz_stdlib.hpp"

#include "common/ui/evidence/evidence_case_panel.hpp"
#include "common/ui/lens_file_picker.hpp"
#include "common/ui/quotation_builder_overlay.hpp"
#include "common/ui/store_object_manager.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/ui/walks.hpp"
#include "common/xanadu/config.hpp"
#include "common/xanadu/framing.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/torrent.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/filesystem_lens.hpp"
#include "common/xanadu/zigzag/lens_uri.hpp"
#include "common/xanadu/zigzag/projection_lens.hpp"
#include "common/xanadu/zigzag/projection_session.hpp"
#include "common/xanadu/zigzag/projection_surface.hpp"
#include "common/xanadu/zigzag/projection_to_zz.hpp"
#include "common/xanadu/zigzag/router_lens.hpp"
#include "common/xanadu/zigzag/sql_lens.hpp"
#include "common/xanadu/zigzag/sql_promotion.hpp"
#include "common/xanadu/zigzag/xanadu_projector.hpp"
#include "common/xanadu/zigzag/zzcore.hpp"

#include "common/ui/hypertime_graph.hpp"
#include "common/ui/link_directory_dialog.hpp"
#include "common/ui/slice/zigzag_commands.hpp"
#include "common/ui/xanadoc/batch_orchestrator.hpp"
#include "common/ui/xanadoc/beams.hpp"
#include "common/ui/xanadoc/branch_convergence_overlay.hpp"
#include "common/ui/xanadoc/bridge_coordinator.hpp"
#include "common/ui/xanadoc/kinetic_tether_overlay.hpp"
#include "common/ui/xanadoc/link_context.hpp"
#include "common/ui/xanadoc/link_panel_overlay.hpp"
#include "common/ui/xanadoc/overview_overlay.hpp"
#include "common/ui/xanadoc/pouch_drawer.hpp"
#include "common/ui/xanadoc/satelloid.hpp"
#include "common/ui/xanadoc/session.hpp"
#include "common/ui/xanadoc/swarm_telescope_overlay.hpp"
#include "common/ui/xanadoc/tenuous_tether.hpp"
#include "common/ui/xanadoc/views.hpp"
#include "common/ui/xanadoc/wireframe_hull.hpp"
#include "common/xanadu/link_navigation.hpp"
#include "common/xanadu/link_panel.hpp"
#include "common/xanadu/reading_place.hpp"
#include "common/xanadu/session_container.hpp"
#include "common/xanadu/store_loader.hpp"
#include <gleditor/caret_motion.hpp>
#include <gleditor/logging.hpp>

namespace fs = std::filesystem;

namespace xuzz {

namespace {

constexpr float kBackgroundDepthZ = -500.0F;

void applyKeymap(
    gleditor::CommandTable &commands, const xanadu::Store &store,
    const std::shared_ptr<zigzag::ZigzagVisualizer> &zigzagPresentation =
        nullptr,
    const std::shared_ptr<zigzag::vortex::VortexHost> &vHost = nullptr) {
  if (vHost) {
    vHost->loadMacrosFromStore(store);
    for (const auto &macroName : vHost->listMacros()) {
      commands.registerOrRebindAction(
          macroName, "User macro: " + macroName,
          [zigzagPresentation, vHost, macroName] {
            if (zigzagPresentation) {
              std::ignore = zigzagPresentation->dispatchAction(macroName);
            } else if (vHost) {
              std::ignore = vHost->dispatchAction(macroName);
            }
          });
    }
  }

  const auto keymap = xanadu::KeymapConfig::fromStore(store);
  for (const auto &[act, comboStr] : keymap.bindings) {
    const auto combo = gleditor::parseKeyCombo(comboStr);
    if (!combo) {
      GLEDITOR_LOG_WARN("xuzz.keymap", "{}: \"{}\" is not a key combination",
                        act, comboStr);
      continue;
    }

    // A binding with arguments is a call: the routine's name is the setting,
    // the arguments are its d.args cells, and nothing is split out of a string.
    if (const auto args = keymap.arguments.find(act);
        args != keymap.arguments.end()) {
      if (!zigzagPresentation) {
        GLEDITOR_LOG_DEBUG("xuzz.keymap", "{}: not a command in this program",
                           act);
        continue;
      }
      commands.registerOrRebindAction(
          act, "Keymap call: " + act,
          [zigzagPresentation, act, callArgs = args->second] {
            std::ignore = zigzagPresentation->dispatchCall(act, callArgs);
          },
          combo->first, combo->second);
      continue;
    }

    // Older default keymaps assigned the same chords to document tabs and
    // dimension bundles. Keep the tab reachable from either keyboard pane;
    // the bundle's explicit Alt binding remains available.
    if (xanadu::canonicalKeymapAction(act).starts_with("std:ui/bundle_")) {
      const bool shadowsTab =
          std::ranges::any_of(keymap.bindings, [&](const auto &binding) {
            return xanadu::canonicalKeymapAction(binding.first)
                       .starts_with("std:xuzz/doc_") &&
                   gleditor::parseKeyCombo(binding.second) == combo;
          });
      if (shadowsTab) continue;
    }

    if (commands.rebind(act, combo->first, combo->second)) {
      GLEDITOR_LOG_DEBUG("xuzz.keymap", "{} bound to {}", act, comboStr);
      continue;
    }

    const auto canonical = xanadu::canonicalKeymapAction(act);
    if (canonical != act &&
        commands.rebind(canonical, combo->first, combo->second)) {
      GLEDITOR_LOG_DEBUG("xuzz.keymap", "{} ({}) bound to {}", canonical, act,
                         comboStr);
      continue;
    }

    const auto legacy = xanadu::legacyKeymapAction(act);
    if (legacy != act && commands.rebind(legacy, combo->first, combo->second)) {
      GLEDITOR_LOG_DEBUG("xuzz.keymap", "{} ({}) bound to {}", legacy, act,
                         comboStr);
      continue;
    }

    if (zigzagPresentation || vHost) {
      commands.registerOrRebindAction(
          act, "Custom keymap action: " + act,
          [zigzagPresentation, vHost, act] {
            if (zigzagPresentation) {
              std::ignore = zigzagPresentation->dispatchAction(act);
            } else if (vHost) {
              std::ignore = vHost->dispatchAction(act);
            }
          },
          combo->first, combo->second);
      GLEDITOR_LOG_DEBUG("xuzz.keymap", "dynamically registered {} bound to {}",
                         act, comboStr);
    } else {
      GLEDITOR_LOG_DEBUG("xuzz.keymap", "{}: not a command in this program",
                         act);
    }
  }

  for (const auto &[kept, shadowed] : commands.conflicts()) {
    GLEDITOR_LOG_WARN("xuzz.keymap",
                      "{} and {} are on the same key; only {} can run", kept,
                      shadowed, kept);
  }
}

class KeyboardPane : public gleditor::PickObserver {
public:
  explicit KeyboardPane(AppStateRef aState) : state(std::move(aState)) {}

  [[nodiscard]] bool inZigzag() const noexcept { return zigzag.load(); }

  [[nodiscard]] std::string scope() const {
    return std::string(zigzag.load() ? xanadu::kKeyScopeZigzag
                                     : xanadu::kKeyScopeDocument);
  }

  void setChangeHandler(std::function<void(bool)> handler) {
    changed = std::move(handler);
  }

  void enterZigzag() {
    if (!zigzag.exchange(true)) {
      {
        std::scoped_lock locker(state->view);
        documentCamera = state->view.pos;
      }
      if (changed) {
        changed(true);
      }
    }
  }

  void leaveZigzag(const bool restoreCamera) {
    if (!zigzag.exchange(false)) {
      return;
    }
    if (restoreCamera) {
      std::scoped_lock locker(state->view);
      state->view.pos = documentCamera;
    }
    if (changed) {
      changed(false);
    }
  }

  [[nodiscard]] bool picked(const render::PickingResult &pick,
                            RenderState & /*state*/) override {
    if (render::tagKindGlyph == pick.tag.kind ||
        render::tagKindPage == pick.tag.kind) {
      leaveZigzag(false);
    } else if (render::tagKindOverlay == pick.tag.kind && pick.semanticTarget &&
               pick.semanticTarget->cellRef) {
      enterZigzag();
    }
    return false;
  }

private:
  AppStateRef state;
  std::atomic<bool> zigzag{false};
  glm::vec3 documentCamera{};
  std::function<void(bool)> changed;
};

} // namespace

XuzzApp::XuzzApp()  = default;
XuzzApp::~XuzzApp() = default;

int XuzzApp::executeCheckAuthorship(const std::string &where) {
  const fs::path given(where);
  const auto record =
      fs::is_directory(given) ? given / xanadu::provenanceFileName : given;
  const auto sig = fs::path(record.string() + ".asc");

  const auto slurp = [](const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string{std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>()};
  };
  xanadu::SignedProvenance sealed{.tsv       = slurp(record),
                                  .signature = slurp(sig)};
  if (sealed.tsv.empty()) {
    std::cerr << "no authorship record at " << record << "\n";
    return 1;
  }

  const auto check = xanadu::verifyProvenance(sealed);
  std::cout << sealed.tsv;
  if (!check.signatureValid) {
    std::cout << "\nxuzz: this record is NOT vouched for -- " << check.detail
              << "\n";
    return 1;
  }
  std::cout << "\nxuzz: signed by " << check.signer << "\n"
            << "      key " << check.fingerprint << "\n"
            << "      "
            << (check.keyTrusted
                    ? "which is a key this keyring trusts"
                    : "which this keyring has no reason to trust -- the "
                      "signature is real, but that it is this person's key is "
                      "only their say-so")
            << "\n";

  if (const auto said = xanadu::parseProvenance(sealed.tsv); said) {
    const auto content = record.parent_path() / xanadu::sealedContentName;
    if (const auto bytes = slurp(content); !bytes.empty()) {
      const auto matches = xanadu::sha256Hex(bytes) == said->contentDigest &&
                           bytes.size() == said->contentLength;
      std::cout << "      "
                << (matches ? "and it is about the content sealed with it"
                            : "BUT THE CONTENT BESIDE IT IS NOT WHAT IT "
                              "DESCRIBES")
                << "\n";
      if (!matches) {
        return 1;
      }
    }
    const auto ops = record.parent_path() / xanadu::sealedOpsName;
    if (said->opsDigest.empty() && 0 == said->opsLength) {
      std::cout
          << "      but it says nothing about the history sealed beside it\n";
      return 0;
    }
    const auto opsBytes  = slurp(ops);
    const auto opsAgrees = xanadu::sha256Hex(opsBytes) == said->opsDigest &&
                           opsBytes.size() == said->opsLength;
    std::cout << "      "
              << (opsAgrees
                      ? "and about the history sealed beside it"
                      : "BUT THE HISTORY BESIDE IT IS NOT WHAT IT DESCRIBES")
              << "\n";
    return opsAgrees ? 0 : 1;
  }
  return 0;
}

int XuzzApp::executeRaster(const std::string &slicePath,
                           const std::string &storePath) {
  const std::string pathToUse = !slicePath.empty() ? slicePath : storePath;
  if (pathToUse.empty() || !fs::exists(pathToUse)) {
    std::cerr << "Error: Store path for rasterization does not exist: "
              << pathToUse << "\n";
    return 1;
  }

  try {
    xanadu::Store store;
    store.load(pathToUse);
    auto versions = store.allVersions();
    if (versions.empty()) {
      versions.push_back(xanadu::MicroversionId::parse("1"));
    }
    auto doc       = zigzag::projectStoreToZigzag(store, versions);
    const auto res = zigzag::rasterizeZzStructure(doc);
    std::cout << res.text << "\n";
    return 0;
  } catch (const std::exception &err) {
    std::cerr << "Error during rasterization: " << err.what() << "\n";
    return 1;
  }
}

int XuzzApp::executeSessionExport(const CliOptions &opts) {
  const fs::path outPath = opts.sessionExportPath;
  if (outPath.empty()) {
    std::cerr << "xuzz session export: missing output package path (--out)\n";
    return 1;
  }

  std::shared_ptr<xanadu::UserPermascroll> userPermascroll;
  if (!opts.permascrollPath.empty()) {
    xanadu::UserPermascroll::Config cfg;
    cfg.storageDir  = opts.permascrollPath;
    userPermascroll = std::make_shared<xanadu::UserPermascroll>(std::move(cfg));
  } else {
    userPermascroll = xanadu::PermascrollRegistry::instance().defaultUser();
  }

  fs::path storeDir = opts.storePath;
  if (!fs::exists(storeDir) && !opts.sessionDoc.empty()) {
    storeDir = xanadu::xanadocsDirectory() / opts.sessionDoc;
  }
  if (!fs::exists(storeDir) &&
      fs::exists(xanadu::xanadocsDirectory() / opts.storePath)) {
    storeDir = xanadu::xanadocsDirectory() / opts.storePath;
  }

  auto storePtr = xanadu::loadStore(storeDir, userPermascroll);
  if (!storePtr) {
    std::cerr << "xuzz session export: failed to load store at " << storeDir
              << "\n";
    return 1;
  }
  auto &store = *storePtr;
  if (store.opCount() == 0) {
    std::cerr << "xuzz session export: store at " << storeDir
              << " has no operations\n";
    return 1;
  }

  const auto &pConfig = userPermascroll->config();
  std::string deviceId =
      pConfig.deviceId.empty() ? "export_device" : pConfig.deviceId;
  if (deviceId == "main") {
    deviceId = "export_device";
  }

  std::string masterFp = std::string(pConfig.masterIdentity.view());
  if (masterFp.empty() || masterFp.size() != 64) {
    masterFp = xanadu::computeSha256Hex(pConfig.deviceKeys.publicKey.bytes);
  }

  std::span<const std::uint8_t, 32> privKey(
      pConfig.deviceKeys.secretKey.bytes.data(), 32);

  std::vector<xanadu::CompactOpNode> explicitOps;
  if (!opts.sessionVersions.empty() || !opts.sessionEditions.empty()) {
    const auto targets =
        store.resolveVersionTargets(opts.sessionVersions, opts.sessionEditions);
    if (!targets.empty()) {
      explicitOps = store.opsInAncestryOf(targets);
    }
  }

  std::vector<xanadu::LinkPackage> selectedLinkPackages;
  if (!opts.sessionLinks.empty()) {
    for (const auto &item : opts.sessionLinks) {
      if (std::filesystem::exists(item)) {
        std::ifstream f(item, std::ios::binary);
        if (f) {
          std::string content((std::istreambuf_iterator<char>(f)),
                              std::istreambuf_iterator<char>());
          if (auto pkg = xanadu::decodeLinkPackage(content)) {
            selectedLinkPackages.push_back(std::move(*pkg));
          }
        }
      } else if (auto pkg = xanadu::decodeLinkPackage(item)) {
        selectedLinkPackages.push_back(std::move(*pkg));
      }
    }
  }

  const bool encrypt = !opts.sessionPassword.empty();
  auto fatPkgRes     = xanadu::createFatStorePackage(
      store, deviceId, privKey, masterFp,
      /*baseVersion=*/{}, /*headVersion=*/{}, encrypt, opts.sessionPassword,
      selectedLinkPackages,
      /*existingDeviceCert=*/std::nullopt,
      /*masterPrivateKey=*/std::nullopt, explicitOps);

  if (!fatPkgRes) {
    std::cerr << "xuzz session export failed: createFatStorePackage error\n";
    return 1;
  }

  auto exportBytesRes = xanadu::exportPackage(*fatPkgRes);
  if (!exportBytesRes) {
    std::cerr << "xuzz session export failed: exportPackage packaging error\n";
    return 1;
  }

  if (outPath.has_parent_path()) {
    std::error_code ec;
    fs::create_directories(outPath.parent_path(), ec);
  }
  std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
  if (!out) {
    std::cerr << "xuzz session export failed: cannot write to " << outPath
              << "\n";
    return 1;
  }
  out.write(reinterpret_cast<const char *>(exportBytesRes->data()),
            static_cast<std::streamsize>(exportBytesRes->size()));

  if (!opts.quiet) {
    std::cout << "xuzz: exported session package to " << outPath.string()
              << " (" << exportBytesRes->size() << " bytes, "
              << (explicitOps.empty() ? store.opCount() : explicitOps.size())
              << " ops)\n";
  }
  return 0;
}

int XuzzApp::executeSessionImport(CliOptions &opts, int /*argc*/,
                                  char ** /*argv*/) {
  const fs::path pkgPath = opts.sessionImportPath;
  if (!fs::exists(pkgPath)) {
    std::cerr << "xuzz session import: package file not found: " << pkgPath
              << "\n";
    return 1;
  }

  fs::path destDir = opts.sessionStationDir;
  if (destDir.empty()) {
    auto stem = pkgPath.stem().string();
    if (stem.ends_with(".tar")) {
      stem = stem.substr(0, stem.size() - 4);
    }
    destDir = xanadu::xanadocsDirectory() / stem;
  }

  std::shared_ptr<xanadu::UserPermascroll> userPermascroll;
  if (!opts.permascrollPath.empty()) {
    xanadu::UserPermascroll::Config cfg;
    cfg.storageDir  = opts.permascrollPath;
    userPermascroll = std::make_shared<xanadu::UserPermascroll>(std::move(cfg));
  } else {
    userPermascroll = xanadu::PermascrollRegistry::instance().defaultUser();
  }

  xanadu::ImportStorePackageOptions importOpts;
  importOpts.passphrase = opts.sessionPassword;

  auto importedRes = xanadu::importStorePackage(pkgPath, destDir, importOpts);
  if (!importedRes) {
    std::cerr << "xuzz session import failed: "
              << xanadu::validationErrorText(importedRes.error()) << "\n";
    return 1;
  }

  if (!opts.quiet) {
    std::cout << "xuzz: imported session package into station: "
              << destDir.string() << "\n";
  }

  opts.storePath        = destDir.string();
  opts.hasExplicitStore = true;
  return 0;
}

int XuzzApp::executeSqlLensRaster(const std::string &uri,
                                  const std::string &sqlBrowse,
                                  const std::string &sqlQuery) {
  // A sql: URI projects a read-only database: schema at open, then any
  // requested browse/query materializes its first page (spec section
  // 5.1's two modes). Read-only by construction -- browse/query mint no
  // ops anywhere.
  auto lens = zigzag::openSqlUri(uri);
  if (!lens) {
    std::cerr << "Error: " << lens.error() << "\n";
    return 1;
  }
  auto *lensPtr = lens->get();
  if (!sqlBrowse.empty()) {
    if (const auto r = lensPtr->browse(sqlBrowse); !r) {
      std::cerr << "Error: browse: " << r.error() << "\n";
      return 1;
    }
  }
  if (!sqlQuery.empty()) {
    if (const auto r = lensPtr->query(sqlQuery, {}); !r) {
      std::cerr << "Error: query: " << r.error() << "\n";
      return 1;
    }
  }
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::ProjectionSession session(std::move(*lens), core);
  (void)session.refresh();
  printProjectionTree(uri, session, core);
  return 0;
}

void XuzzApp::printProjectionTree(const std::string &label,
                                  zigzag::ProjectionSession &session,
                                  zigzag::vortex::VortexCore &core) {
  auto &arena          = core.arena();
  const auto dRole     = core.findOrMintDimension("d.role");
  const auto dMime     = core.findOrMintDimension("d.mime");
  const auto dContains = core.findOrMintDimension(
      std::string(zigzag::genericDimName(zigzag::GenericDim::Containment)));
  const auto dSeq = core.findOrMintDimension(
      std::string(zigzag::genericDimName(zigzag::GenericDim::Sequence)));

  auto attr = [&](zigzag::CellRef c, zigzag::DimRef d) -> std::string {
    auto nb = arena.linked(c, d, zigzag::Posward);
    return nb.has_value() ? arena.textOf(*nb) : std::string{};
  };

  std::cout << "lens: " << label << " -> " << session.cellCount() << " cells, "
            << session.roots().size() << " root(s)\n";

  auto printTree = [&](auto &&self, zigzag::CellRef cell, int depth) -> void {
    std::string indent(static_cast<std::size_t>(depth) * 2, ' ');
    std::cout << indent << arena.textOf(cell) << "  [" << attr(cell, dRole)
              << ", " << attr(cell, dMime) << "]\n";
    auto child = arena.linked(cell, dContains, zigzag::Posward);
    for (auto cur = child; cur.has_value();
         cur      = arena.linked(*cur, dSeq, zigzag::Posward)) {
      self(self, *cur, depth + 1);
    }
  };
  for (const auto root : session.roots()) {
    printTree(printTree, root, 0);
  }
}

/// The interactive half of --lens: a live projection session whose
/// refreshIfChanged() runs at each frame's quiesced point, re-adopting
/// the arena into the visualizer when the source moved (the funnel's
/// app side).
class LensSurfaceContributor : public gleditor::FrameContributor {
public:
  LensSurfaceContributor(std::unique_ptr<zigzag::ProjectionLens> lens,
                         zigzag::ZigzagVisualizer &viz, std::string label,
                         xanadu::Store &annotationStore)
      : surface_(std::move(lens)), annotationStore_(annotationStore),
        label_(std::move(label)), viz_(viz) {
    // A lens slice has no engine_; its cell edits route here and dirty
    // the projection's cell -- lens.commit flushes them to the source.
    viz_.setOnExternalCellEdit([this](zigzag::CellID id,
                                      std::string_view text) {
      const std::lock_guard lock(surfaceMutex_);
      // The id a gesture carries is the store-minted one; the
      // session's keyFor only knows the projected doc's ids.
      const auto projected = viz_.adoptedProjectedId(id);
      if (!projected.has_value()) {
        return false;
      }
      const auto key =
          surface_.session().keyFor(static_cast<zigzag::CellRef>(*projected));
      return key.has_value() &&
             surface_.session().editContent(*key, text).has_value();
    });
  }
  void drawFrame(gleditor::FrameContext & /*ctx*/) override {
    // swapLens releases the old session on the event thread; without the
    // lock a frame could dereference it mid-teardown.
    const std::lock_guard lock(surfaceMutex_);
    const bool wasAdopted = adopted_.exchange(true);
    if (!wasAdopted || surface_.session().refreshIfChanged()) {
      if (viewSuspended_.load()) {
        // A transient document (the file picker's tree) owns the slice
        // view; the refresh above still ran, only the adoption waits.
        return;
      }
      // Keep the reader's cell: a live re-adopt restores whatever is
      // focused now, a resume (post-picker) the cell suspendView captured,
      // a swap nothing -- the reader lands on the new source's root.
      // focusCellId() is a minted-store id; the arena only knows the
      // projected doc's ids, so the map translates both directions.
      const auto focus =
          wasAdopted ? focusedProjectedRef() : resumeFocus_.load();
      viz_.adoptDocument(
          zigzag::projectionToZz(label_, surface_.session(), surface_.arena()),
          label_);
      if (focus.has_value() && surface_.arena().contains(*focus)) {
        if (const auto minted = viz_.adoptedMintedId(*focus);
            minted.has_value()) {
          viz_.focusCell(static_cast<zigzag::CellRef>(*minted));
        }
      }
      GLEDITOR_LOG_INFO("xuzz.lens", "{} -> {} cells adopted", label_,
                        surface_.session().cellCount());
    }
  }
  [[nodiscard]] bool busy() const override { return false; }

  /// The session, for callers driving lens verbs (browse/query happen
  /// before the session wraps the lens; materialize/commit later).
  [[nodiscard]] zigzag::ProjectionSession &session() {
    return surface_.session();
  }

  /// Swap the projected source: arena, core and session are rebuilt in
  /// one ProjectionSurface::reset (a CellRef from the old surface would
  /// be a wild address in the new arena). The fresh projection is adopted
  /// by the next drawFrame -- adopting here would race a queued document
  /// emission landing on the render thread, and every adoption of this
  /// view must serialize there. Throws what the projection throws; the
  /// old surface survives a failed one.
  LensSurfaceContributor *swapLens(std::unique_ptr<zigzag::ProjectionLens> lens,
                                   std::string newLabel) {
    const std::lock_guard lock(surfaceMutex_);
    surface_.reset(std::move(lens));
    promotion_.reset(); // it borrows the old surface's SqlLens
    label_ = std::move(newLabel);
    resumeFocus_.store(std::nullopt); // a new source lands on its own root
    adopted_.store(false);
    viewSuspended_.store(false);
    return this;
  }

  /// Pause adoption while a transient document owns the slice view,
  /// remembering the reader's cell so resumeView() can land them back on
  /// it; resumeView() then marks the surface for a fresh adopt next frame.
  void suspendView() {
    const std::lock_guard lock(surfaceMutex_);
    resumeFocus_.store(focusedProjectedRef());
    viewSuspended_.store(true);
  }
  void resumeView() {
    if (viewSuspended_.exchange(false)) {
      adopted_.store(false);
    }
  }

  /// A waitable descriptor for an event loop's wait path -- the lens's
  /// own change signal (inotify fd on Linux).
  [[nodiscard]] std::optional<int> waitableFd() const noexcept {
    const std::lock_guard lock(surfaceMutex_);
    return surface_.session().lens().waitableFd();
  }

  /// Materialize the next deferred window page -- the next-page
  /// gesture. False when nothing is stubbed or the lens isn't windowed.
  [[nodiscard]] bool materializeNextStub() {
    const std::lock_guard lock(surfaceMutex_);
    auto *w =
        dynamic_cast<zigzag::WindowedLens *>(surface_.session().lensMut());
    if (w == nullptr) {
      return false;
    }
    const auto stub = w->nextStub();
    if (!stub.has_value()) {
      return false;
    }
    const auto r = w->materializePage(*stub);
    if (!r) {
      return false;
    }
    (void)surface_.session().refresh();
    readoptKeepingFocus();
    return true;
  }

  /// The cross-lens "open" gesture: mount the focused filesystem cell's
  /// delegate lens (GitLens/LogLens/ConfigLens) under it -- a
  /// RouterLens hop in. Focus stays on the cell it was on.
  [[nodiscard]] bool openFocusedDelegate() {
    const std::lock_guard lock(surfaceMutex_);
    auto *router = routerLens();
    if (router == nullptr) {
      return false;
    }
    const auto key = focusedKey();
    if (!key.has_value() || !router->open(*key).has_value()) {
      return false;
    }
    (void)surface_.session().refresh();
    readoptKeepingFocus();
    return true;
  }

  /// The cross-lens "back" gesture: unmount the delegate at or above
  /// the focus and land the reader on the mount cell it came through.
  [[nodiscard]] bool backOutOfMount() {
    const std::lock_guard lock(surfaceMutex_);
    auto *router = routerLens();
    if (router == nullptr) {
      return false;
    }
    const auto key = focusedKey();
    if (!key.has_value()) {
      return false;
    }
    const auto mount = router->mountBoundary(*key);
    if (!mount.has_value() || !router->unmount(*mount).has_value()) {
      return false;
    }
    (void)surface_.session().refresh();
    readoptKeepingFocus();
    // One hop out lands on the mount cell -- the delegate's own cells
    // just stale-marked, so staying on them would strand the reader.
    // cellFor answers in the arena's space; focusCell speaks minted.
    if (const auto cell = surface_.session().cellFor(*mount);
        cell.has_value()) {
      if (const auto minted =
              viz_.adoptedMintedId(static_cast<zigzag::CellID>(*cell));
          minted.has_value()) {
        viz_.focusCell(static_cast<zigzag::CellRef>(*minted));
      }
    }
    return true;
  }

  /// Commit dirty edits through the lens (the write gesture).
  [[nodiscard]] bool commitDirty() {
    const std::lock_guard lock(surfaceMutex_);
    const auto c = surface_.session().commit();
    GLEDITOR_LOG_INFO("xuzz.lens", "{}: {} dirty edit(s), commit {}", label_,
                      surface_.session().dirtyCount(),
                      c.has_value() ? "applied" : c.error().c_str());
    return c.has_value();
  }

  /// Promote the focused subject (row) or page into the annotation
  /// store -- the U-L5 crossing's user half.
  [[nodiscard]] bool promoteFocused() {
    const std::lock_guard lock(surfaceMutex_);
    const auto key = focusedKey();
    if (!key.has_value()) {
      return false;
    }
    auto *sql = sqlLens();
    if (sql == nullptr) {
      return false;
    }
    if (!promotion_) {
      promotion_ =
          std::make_unique<zigzag::SqlPromotion>(*sql, annotationStore_);
    }
    if (const auto r = promotion_->ensureReady(); !r) {
      return false;
    }
    // Subject first, then page -- the same gesture with the envelope
    // built for the key's own shape.
    if (const auto s = promotion_->promoteSubject(*key); s.has_value()) {
      return true;
    }
    const auto p = promotion_->promotePage(*key);
    return p.has_value();
  }

private:
  /// The focused minted-store id as the projected doc's own cell ref --
  /// the translator every focus-derived verb goes through. A gesture
  /// that landed on a cell the current adoption doesn't map (focus on
  /// a stale cell after a remint, say) yields no ref and the verb is a
  /// no-op rather than a wrong-source call.
  [[nodiscard]] std::optional<zigzag::CellRef> focusedProjectedRef() const {
    const auto focus = viz_.focusCellId();
    if (!focus) return std::nullopt;
    const auto projected = viz_.adoptedProjectedId(*focus);
    if (!projected.has_value()) {
      return std::nullopt;
    }
    return static_cast<zigzag::CellRef>(*projected);
  }
  [[nodiscard]] std::optional<zigzag::ExternalKey> focusedKey() const {
    const auto ref = focusedProjectedRef();
    return ref.has_value() ? surface_.session().keyFor(*ref) : std::nullopt;
  }

  [[nodiscard]] zigzag::SqlLens *sqlLens() {
    return dynamic_cast<zigzag::SqlLens *>(surface_.session().lensMut());
  }

  /// The lens as a RouterLens when --lens named a directory -- the
  /// cross-lens mount/unmount gestures are its verbs.
  [[nodiscard]] zigzag::RouterLens *routerLens() {
    return dynamic_cast<zigzag::RouterLens *>(surface_.session().lensMut());
  }

  /// Re-adopt the projection and restore the reader's cell: refs are
  /// stable across refreshes, so a still-present focus survives. The
  /// minted-store id dies with the adoption -- the projected id is the
  /// thing that carries over and translates back to a fresh minted one.
  void readoptKeepingFocus() {
    const auto focus = focusedProjectedRef();
    viz_.adoptDocument(
        zigzag::projectionToZz(label_, surface_.session(), surface_.arena()),
        label_);
    if (focus.has_value() && surface_.arena().contains(*focus)) {
      if (const auto minted = viz_.adoptedMintedId(*focus);
          minted.has_value()) {
        viz_.focusCell(static_cast<zigzag::CellRef>(*minted));
      }
    }
  }

private:
  zigzag::ProjectionSurface surface_;
  /// Serializes surface_/viz_ access: drawFrame is render-thread, the
  /// verb gestures and swapLens run on the event thread.
  mutable std::mutex surfaceMutex_;
  std::unique_ptr<zigzag::SqlPromotion> promotion_;
  xanadu::Store &annotationStore_;
  std::string label_;
  zigzag::ZigzagVisualizer &viz_;
  std::atomic<bool> adopted_{false};
  std::atomic<bool> viewSuspended_{false};
  /// suspendView's captured focus, as a projected (arena-space) ref:
  /// the minted id would be a wild address in the re-adopted slice.
  /// optional so "no focus held" is a value, not a magic ref.
  std::atomic<std::optional<zigzag::CellRef>> resumeFocus_{std::nullopt};
};

int XuzzApp::executeLensRaster(const std::string &lensPath,
                               const std::string &sqlBrowse,
                               const std::string &sqlQuery) {
  // A sql: URI (or a bare .db path, the shorthand) projects through
  // SqlLens; anything else stays a FilesystemLens path.
  if (lensPath.starts_with("sql:") || lensPath.ends_with(".db") ||
      lensPath.ends_with(".sqlite") || lensPath.ends_with(".sqlite3")) {
    return executeSqlLensRaster(lensPath, sqlBrowse, sqlQuery);
  }
  if (!sqlBrowse.empty() || !sqlQuery.empty()) {
    std::cerr << "Error: --sql-browse/--sql-query need a sql: lens\n";
    return 1;
  }
  // The scheme'd lenses dispatch through openLensUri (cfg:/log:/git:/
  // journal:/dir:); a bare path stays the FilesystemLens it always was.
  if (lensPath.starts_with("cfg:") || lensPath.starts_with("log:") ||
      lensPath.starts_with("git:") || lensPath.starts_with("journal:") ||
      lensPath.starts_with("dir:")) {
    auto lens = zigzag::openLensUri(lensPath);
    if (!lens) {
      std::cerr << "Error: " << lens.error() << "\n";
      return 1;
    }
    try {
      zigzag::ArenaManifold arena;
      zigzag::vortex::VortexCore core(arena);
      zigzag::ProjectionSession session(std::move(*lens), core);
      printProjectionTree(lensPath, session, core);
      return 0;
    } catch (const std::exception &err) {
      std::cerr << "Error projecting lens: " << err.what() << "\n";
      return 1;
    }
  }
  // A bare path (or a union:/dir: URI) opens through the same dispatch
  // as the interactive surface.
  auto lens = zigzag::openLensUri(lensPath);
  if (!lens) {
    std::cerr << "Error: " << lens.error() << "\n";
    return 1;
  }
  try {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core(arena);
    zigzag::ProjectionSession session(std::move(*lens), core);
    printProjectionTree(lensPath, session, core);
    return 0;
  } catch (const std::exception &err) {
    std::cerr << "Error during lens projection: " << err.what() << "\n";
    return 1;
  }
}

int XuzzApp::run(const int argc, char **argv) {
  const auto state    = std::make_shared<AppState>();
  const bool detailed = CliParser::wantsEveryOption(argc, argv);

  argparse::ArgumentParser parser("xuzz", TOSTRING(GLEDITOR_VERSION));
  CliParser::buildParser(parser, detailed);
  if (detailed) {
    std::cout << parser << "\n";
    return 0;
  }

  const auto maybeOpts = CliParser::parse(parser, state, argc, argv);
  if (!maybeOpts) {
    return 1;
  }
  auto opts = *maybeOpts;

  if (opts.showConfig) {
    std::cout << "# " << xanadu::configPath() << "\n"
              << xanadu::loadConfig().toTsv();
    return 0;
  }

  if (!opts.checkAuthorshipPath.empty()) {
    return executeCheckAuthorship(opts.checkAuthorshipPath);
  }

  // --lens rasters when the run is a raster; an interactive open flows
  // on and the projected source becomes the slice view below.
  if (!opts.lensPath.empty() && (opts.headless || opts.rasterMode)) {
    return executeLensRaster(opts.lensPath, opts.sqlBrowse, opts.sqlQuery);
  }

  if (opts.rasterMode) {
    return executeRaster(opts.slicePath, opts.storePath);
  }

  if (opts.isSessionExport) {
    return executeSessionExport(opts);
  }

  if (opts.isSessionImport) {
    const int rc = executeSessionImport(opts, argc, argv);
    if (rc != 0 || opts.headless) {
      return rc;
    }
  }

  // 1. Initialize sovereign Permascroll
  std::shared_ptr<xanadu::UserPermascroll> userPermascroll;
  if (!opts.permascrollPath.empty()) {
    xanadu::UserPermascroll::Config config;
    config.storageDir = opts.permascrollPath;
    userPermascroll =
        std::make_shared<xanadu::UserPermascroll>(std::move(config));
  } else {
    userPermascroll = xanadu::PermascrollRegistry::instance().defaultUser();
  }

  // 2. Initialize Session
  auto session =
      std::make_unique<xanadu::Session>(opts.storePath, userPermascroll);
  if (!opts.testPublicationSwarm.empty()) {
    std::vector<std::pair<std::string, std::uint16_t>> nodes;
    for (const auto &node :
         parser.get<std::vector<std::string>>("--dht-node")) {
      const auto colon = node.rfind(':');
      if (colon == std::string::npos)
        throw std::invalid_argument("DHT node requires HOST:PORT");
      std::size_t consumed = 0;
      const auto number    = std::stoul(node.substr(colon + 1), &consumed);
      if (consumed != node.size() - colon - 1 || number == 0 || number > 65535)
        throw std::invalid_argument("invalid DHT node port");
      nodes.emplace_back(node.substr(0, colon),
                         static_cast<std::uint16_t>(number));
    }
    session->configureTestPublicationSwarm(opts.testPublicationSwarm,
                                           std::move(nodes));
  }
  state->onDecoratedInsert = [&session](Doc &doc, const std::uint32_t at,
                                        const std::uint32_t length,
                                        const gleditor::DecorationMask mask) {
    session->markDecorated(doc, at, length, mask);
  };

  // 3. Batch Orchestration
  const auto batchRes =
      xanadu::BatchOrchestrator::execute(*session, parser, opts.quiet);
  if (batchRes.shouldExit) {
    return batchRes.exitCode;
  }
  std::vector<std::pair<std::size_t, xanadu::MicroversionId>> readPublications;
  std::size_t openingStore = 0;
  auto opening             = batchRes.opening;
  const auto extraImports  = batchRes.extraImports;

  if (parser.present<std::vector<std::string>>("--read")) {
    for (const auto &file : parser.get<std::vector<std::string>>("--read")) {
      const auto opened = session->readPublication(file);
      readPublications.push_back(opened);
      opts.read.push_back(opened.second);
    }
    session->save(0);
  }

  if (opening.isZero()) {
    if (!opts.askedVersion.empty()) {
      opening = xanadu::MicroversionId::parse(opts.askedVersion);
    } else if (!opts.read.empty()) {
      opening      = opts.read.front();
      openingStore = readPublications.front().first;
    } else {
      opening = session->store(0).latest();
    }
  }

  if (!opts.publishAs.empty()) {
    const auto manifest = session->publishDocument(
        opening,
        xanadu::Session::PublishRequest{.salt       = opts.publishAs,
                                        .title      = opts.publishAs,
                                        .author     = {},
                                        .extra      = {},
                                        .passphrase = {}},
        openingStore);
    if (!opts.quiet) {
      std::cout << "xuzz: prepared " << opening.str() << " as " << manifest
                << "\n";
    }
  }

  if (!opts.quiet) {
    const std::string progName = fs::path(argv[0]).filename().string();
    std::cout << progName << " " << TOSTRING(GLEDITOR_VERSION) << ": "
              << session->store(0).opCount() << " operations in "
              << session->path(0) << ", opening " << opening.str() << "\n";
  }

  if (opts.headless) {
    session->saveAll();
    for (const auto &result : session->waitForContentRetention()) {
      if (!result.outcome)
        throw std::runtime_error(
            "draft saved; offline quotations unavailable: " +
            result.outcome.error());
    }
    return 0;
  }

  // 4. Renderer & Graphical Subsystems
  auto renderer = Renderer::create(state, opts.backend);

  xanadu::ui::HypertimeGraph map(
      "",
      [&session](const std::size_t index) -> const xanadu::Store & {
        return session->store(index);
      },
      [&session] { return session->generation(); });
  map.setVisible(opts.mapVisible);

  xanadu::PouchDrawer pouchDrawer(*session, renderer);
  pouchDrawer.setOpen(opts.pouchOpen, false);

  if (!opts.aliases.empty()) {
    for (const auto &spec : opts.aliases) {
      const auto colon = spec.find(':');
      if (colon != std::string::npos) {
        const auto verStr   = spec.substr(0, colon);
        const auto aliasStr = spec.substr(colon + 1);
        const auto targetId = xanadu::MicroversionId::parse(verStr);
        auto &st            = session->store(0);
        try {
          const auto latest = st.latest();
          if (!latest.isZero()) {
            st.designateEdition(latest, aliasStr, targetId);
          } else {
            st.setVersionAnnotation(targetId, {.alias       = aliasStr,
                                               .description = {},
                                               .tag         = {},
                                               .timestamp   = {}});
          }
        } catch (...) {
          st.setVersionAnnotation(targetId, {.alias       = aliasStr,
                                             .description = {},
                                             .tag         = {},
                                             .timestamp   = {}});
        }
      }
    }
  }

  if (!opts.compares.empty()) {
    for (const auto &spec : opts.compares) {
      std::stringstream ss(spec);
      std::string item;
      while (std::getline(ss, item, ',')) {
        if (!item.empty()) {
          map.toggleComparison(xanadu::MicroversionId::parse(item));
        }
      }
    }
  }

  if (opts.compareDiff) {
    map.setComparisonPage(true);
  }

  xanadu::ImageOverlay images{std::string{}};
  auto docSwitcher = std::make_shared<gleditor::DocumentSwitcher>();
  gleditor::Form publishForm;

  xanadu::Views views(*session, renderer, map, images, publishForm, state,
                      docSwitcher);

  xanadu::SwarmCatalog swarmCatalog;
  views.setPublicationCatalog(&swarmCatalog);
  try {
    (void)session->publicationSubscriptions();
  } catch (const std::exception &error) {
    GLEDITOR_LOG_DEBUG("xuzz.publication", "Subscription cache refused: {}",
                       error.what());
  }
  try {
    for (const auto &key : session->publicationDiscovery().followedAuthors())
      swarmCatalog.followAuthor(key);
    for (const auto &catalog : session->publicationDiscovery().cachedCatalogs())
      swarmCatalog.ingestAuthorCatalog(catalog);
  } catch (const std::exception &error) {
    GLEDITOR_LOG_DEBUG("xuzz.discovery", "Cached catalog refused: {}",
                       error.what());
  }
  xanadu::SwarmTelescopeOverlay swarmTelescope(swarmCatalog, renderer, "");
  swarmTelescope.setOnSummon([&views](const xanadu::PublicationEntry &entry) {
    views.summonPublication(entry);
  });
  swarmTelescope.setOnDiscover([&views](const std::string &query) {
    views.discoverPublications(query);
  });
  if (opts.telescopeVisible) {
    swarmTelescope.setVisible(true);
  }

  xanadu::QuotationBuilderOverlay quotationOverlay(
      session->store(),
      session->views().empty() ? xanadu::MicroversionId{}
                               : session->versionOf(0),
      renderer, &swarmCatalog, "",
      [&session] {
        std::vector<xanadu::Store *> openStores;
        for (std::size_t i = 0; i < session->storeCount(); ++i) {
          openStores.push_back(&session->store(i));
        }
        return openStores;
      },
      [&session](const xanadu::MicroversionId newVersion,
                 const zigzag::CellRef /*quotationCell*/) {
        if (!session->views().empty()) {
          auto &view   = session->views()[0];
          view.version = newVersion;
          view.pieces  = session->store().rebuild(newVersion, view.selection);
        }
      });

  xanadu::StoreObjectManager storeObjectManager(
      session->store(), "",
      [&views, &session](const std::uint32_t birthOp,
                         const xanadu::StructureKind /*kind*/,
                         const bool shouldBeOpen) {
        if (!shouldBeOpen) {
          for (std::size_t i = 0; i < session->views().size(); ++i) {
            if (session->views()[i].selection ==
                xanadu::XanadocSelection::birth(birthOp)) {
              views.closeDocument(static_cast<std::uint32_t>(i));
              break;
            }
          }
        } else {
          const auto ver = session->store().latest();
          views.showAlongside(ver, 0.0F, 0,
                              xanadu::XanadocSelection::birth(birthOp));
        }
      },
      [&views, &session](const xanadu::StructureKind kind) {
        auto &st                      = session->store();
        const auto parent             = st.latest();
        const auto [newVer, newBirth] = [&] {
          if (kind == xanadu::StructureKind::Slice) {
            const auto name = "Slice " + std::to_string(st.opCount() + 1);
            if (!st.homeCell()) {
              const auto version = st.sliceGenesis(parent, name);
              // Genesis also mints home/d.dims; its head is not the Slice
              // birth.
              return std::pair{version, st.sliceBirth().value()};
            }
            const auto version = st.makeSlice(parent, name);
            return std::pair{version,
                             st.segmentedOps().indexOf(version).value()};
          }
          const auto name    = "Document " + std::to_string(st.opCount() + 1);
          const auto version = st.makeXanadoc(parent, name);
          return std::pair{version, st.segmentedOps().indexOf(version).value()};
        }();
        views.showAlongside(newVer, 0.0F, 0,
                            xanadu::XanadocSelection::birth(newBirth));
      },
      [&views, &session](const std::uint32_t birthOp) {
        for (std::size_t i = 0; i < session->views().size(); ++i) {
          if (session->views()[i].selection ==
              xanadu::XanadocSelection::birth(birthOp)) {
            views.closeDocument(static_cast<std::uint32_t>(i));
            break;
          }
        }
      },
      [&session](const std::uint32_t birthOp) -> bool {
        for (const auto &v : session->views()) {
          if (v.selection == xanadu::XanadocSelection::birth(birthOp)) {
            return true;
          }
        }
        return false;
      });

  xanadu::evidence::EvidenceCasePanel evidenceCasePanel(userPermascroll);

  docSwitcher->setCloseHandler([&views](const std::uint32_t docIndex) {
    views.closeDocument(docIndex);
  });
  docSwitcher->setNewDocHandler([&views]() { views.newDocument(); });
  docSwitcher->setManagerHandler(
      [&storeObjectManager]() { storeObjectManager.toggle(); });
  docSwitcher->setSelectHandler([&renderer](const std::uint32_t docIndex) {
    renderer->runWithState([&renderer, docIndex](RenderState &rState) {
      if (docIndex < rState.docs.size() && rState.docs[docIndex]) {
        auto *const caret = renderer->editCaret();
        if (caret) {
          caret->placeAt(docIndex, 0);
        }
      }
    });
  });

  state->wheelHandler = [&views](float /*wx*/, float wy,
                                 std::uint16_t /*mods*/) -> bool {
    if (!views.onionSkinMode()) {
      return false;
    }
    if (wy > 0.1F) {
      views.cycleOnionSkin(-1);
      return true;
    }
    if (wy < -0.1F) {
      views.cycleOnionSkin(1);
      return true;
    }
    return false;
  };

  pouchDrawer.setUseHandler([&views,
                             &pouchDrawer](const xanadu::PouchItem &item) {
    views.transcludeSpansAtCaret({item.span}, pouchDrawer.manager().store());
  });

  pouchDrawer.setSwingBackHandler(
      [&views](const xanadu::PouchItem &item) { views.swingBackToSpan(item); });

  xanadu::KineticTetherEngine kineticTetherEngine;
  pouchDrawer.setDismissHandler(
      [&kineticTetherEngine] { kineticTetherEngine.cancelDrag(); });
  xanadu::KineticTetherOverlay kineticTetherOverlay(kineticTetherEngine);
  xanadu::WireframeHullOverlay wireframeHullOverlay(renderer);
  views.setWireframeOverlay(&wireframeHullOverlay);
  kineticTetherEngine.setVoidSpawnHandler(
      [&views](const xanadu::TetherPayload &payload, const float sx,
               const float sy) {
        views.spawnTranscludedDocument(payload, sx, sy);
      });

  auto radialMenu = std::make_shared<gleditor::RadialMenu>();

  xanadu::LinkBeams links(*session, renderer);
  links.setVisible(!opts.noBeams);
  links.setSworph(!opts.noSworph);
  views.setComparisonCameraReady([&links] {
    if (links.busy()) return false;
    links.releaseCamera();
    return true;
  });
  if (opts.physicsEnabled) {
    links.setPhysicsEnabled(true);
  }
  xanadu::TenuousTetherOverlay tenuousTetherOverlay(renderer, nullptr);
  links.setTetherOverlay(&tenuousTetherOverlay);
  xanadu::SatelloidOverlay satelloidOverlay(renderer);
  links.setSatelloidOverlay(&satelloidOverlay);

  const auto readablePx = [wholePages =
                               opts.wholePages](const float configured) {
    return wholePages ? 0.0F : configured;
  };
  views.setReadableTextPx(readablePx(xanadu::LayoutConfig{}.readableTextPx));
  links.setReadableTextPx(readablePx(xanadu::LayoutConfig{}.readableTextPx));

  xanadu::LinkContext linkContext(*session);
  linkContext.setUnavailableHandler([state](std::string message) {
    state->showDialog(render::DiagnosticSeverity::Warning,
                      "Link endpoint unavailable", std::move(message));
  });
  views.sourceLeaving = [&linkContext] { linkContext.recordReadingOrigin(); };
  views.sourceEntered = [&linkContext](const xanadu::OccurrenceSite &site) {
    linkContext.recordSourceArrival(site);
  };
  views.selectIndependentLink = [&linkContext](const xanadu::LinkKey &key) {
    std::ignore = linkContext.execute(xanadu::nav::SelectLink{.key = key});
  };
  views.packageVisibilityChanged = [&linkContext] {
    linkContext.packageVisibilityChanged();
  };
  KeyboardPane keyboardPane(state);
  renderer->addPickObserver(&keyboardPane);

  xanadu::LinkPanelOverlay linkPanel(linkContext, *session);
  linkContext.setDocumentEntryHandler([&views, &keyboardPane, &linkContext,
                                       &links, &state, &linkPanel,
                                       &renderer](const std::size_t viewIndex,
                                                  const xanadu::Extent range,
                                                  RenderState &rState) {
    const auto visible = linkPanel.visibleCompanions();
    std::vector<xanadu::DocumentSite> companions(visible.begin(),
                                                 visible.end());
    keyboardPane.leaveZigzag(false);
    links.releaseCamera();
    views.cancelReadingFrame();
    views.focusSpanAt(rState, viewIndex, range.start, range.end);
    if (const auto caret = renderer->editCaret())
      linkPanel.noteNavigationSelection(*caret, linkContext.enteredLink());
    if (viewIndex >= rState.docs.size() || !rState.docs[viewIndex]) return;
    const auto &focused = *rState.docs[viewIndex];
    const auto anchor   = focused.anchorFor(range.start);
    const auto point    = anchor ? focused.worldPoint(*anchor) : std::nullopt;
    const auto selected = linkContext.selection();
    if (!point || !selected || !selected->occurrences) return;
    // Keep previously visible companion geometry when a cursor is unchosen.
    // Framing a page does not choose a navigation occurrence or record a visit.
    for (const auto side : {xanadu::LinkSide::Left, xanadu::LinkSide::Right}) {
      const auto &cursor  = selected->cursor(side);
      const auto &members = selected->occurrences->members(side);
      if (!cursor.member || !cursor.occurrence ||
          *cursor.member >= members.size() ||
          *cursor.occurrence >= members[*cursor.member].occurrences.size())
        continue;
      const auto *site = std::get_if<xanadu::DocumentSite>(
          &members[*cursor.member].occurrences[*cursor.occurrence].site);
      if (site) {
        std::erase_if(companions, [&](const auto &visibleSite) {
          return linkContext.viewIndexOf(visibleSite) ==
                 linkContext.viewIndexOf(*site);
        });
        companions.push_back(*site);
      }
    }
    if (const auto origin = linkContext.originSite();
        origin && std::ranges::none_of(companions, [&](const auto &site) {
          return linkContext.viewIndexOf(site) != viewIndex;
        })) {
      if (const auto *site = std::get_if<xanadu::DocumentSite>(&*origin))
        if (std::ranges::find(companions, *site) == companions.end())
          companions.push_back(*site);
    }
    for (const auto &site : companions) {
      const auto other = linkContext.viewIndexOf(site);
      if (!other || *other == viewIndex || *other >= rState.docs.size() ||
          !rState.docs[*other])
        continue;
      auto &companion        = *rState.docs[*other];
      const auto otherAnchor = companion.anchorFor(site.range.start);
      const auto otherPoint =
          otherAnchor ? companion.worldPoint(*otherAnchor) : std::nullopt;
      if (!otherPoint) continue;
      const auto focusedFrame   = focused.pageFrame(anchor->pageIndex);
      const auto companionFrame = companion.pageFrame(otherAnchor->pageIndex);
      if (!focusedFrame || !companionFrame) continue;
      const auto pageEdges = [](const Doc::PageFrame &frame) {
        return std::array{
            glm::vec3(frame.localToWorld *
                      glm::vec4(frame.leftPx, frame.topPx, 0, 1)),
            glm::vec3(frame.localToWorld *
                      glm::vec4(frame.rightPx, frame.topPx, 0, 1))};
      };
      const auto targetEdges = pageEdges(*focusedFrame);
      const auto sourceEdges = pageEdges(*companionFrame);
      const auto gap         = focusedFrame->marginPx *
                       glm::length(glm::vec3(focusedFrame->localToWorld[0]));
      auto model = companion.modelMatrix();
      model[3].y += point->y - otherPoint->y;
      model[3].x += otherPoint->x >= point->x
                        ? targetEdges[1].x + gap - sourceEdges[0].x
                        : targetEdges[0].x - gap - sourceEdges[1].x;
      const auto delta =
          glm::vec3(model[3]) - glm::vec3(companion.modelMatrix()[3]);
      companion.animateMoveTo(*renderer->animTimeline(), glm::vec3(model[3]),
                              0);
      const auto paired = *otherPoint + delta;
      {
        const auto page      = focused.page(anchor->pageIndex);
        const auto otherPage = companion.page(otherAnchor->pageIndex);
        if (page && otherPage) {
          std::scoped_lock lock(state->view);
          auto &camera = state->view;
          const float aspect =
              camera.screenHeight > 0
                  ? static_cast<float>(camera.screenWidth) / camera.screenHeight
                  : 1.F;
          const std::array movedEdges{sourceEdges[0] + delta,
                                      sourceEdges[1] + delta};
          const float left  = std::min(targetEdges[0].x, movedEdges[0].x);
          const float right = std::max(targetEdges[1].x, movedEdges[1].x);
          camera.pos.x      = (left + right) * .5F;
          camera.pos.y      = point->y;
          auto distance     = gleditor::spatial::framingDistance(
              right - left, anchor->height * Doc::pixelsToWorld, camera.fov,
              aspect);
          if (const auto readable = xanadu::readableCameraDistance(
                  anchor->height * Doc::pixelsToWorld,
                  static_cast<float>(camera.screenHeight), camera.fov,
                  views.readableTextPx()))
            distance = std::min(distance, *readable);
          camera.pos.z = std::max(point->z, paired.z) + distance;
        }
      }
    }
  });
  linkContext.setCaretQuery(
      [&renderer]() -> std::optional<xanadu::LinkContext::CaretPosition> {
        const auto *const caret = renderer->editCaret();
        if (nullptr == caret || !caret->active()) {
          return std::nullopt;
        }
        return xanadu::LinkContext::CaretPosition{
            .view   = caret->documentIndex(),
            .offset = caret->byteOffset(),
            .selection =
                caret->hasSelection()
                    ? std::optional<xanadu::Extent>{{caret->selectionStart(),
                                                     caret->selectionEnd()}}
                    : std::nullopt};
      });
  links.setLinkContext(&linkContext);

  xanadu::ui::LinkDirectoryDialog linkDirectory(linkContext,
                                                state->defaultFontName);
  if (opts.linkDirectoryDrawer) {
    linkDirectory.setDisplayMode(
        xanadu::ui::DirectoryDisplayMode::DockedDrawer);
  }
  if (!opts.linkDirectorySearch.empty()) {
    linkDirectory.setSearchQuery(opts.linkDirectorySearch);
  }
  if (!opts.linkDirectoryFilter.empty()) {
    if (opts.linkDirectoryFilter == "quotation") {
      linkDirectory.setTypeFilter(xanadu::LinkType::Quotation);
    } else if (opts.linkDirectoryFilter == "comment") {
      linkDirectory.setTypeFilter(xanadu::LinkType::Comment);
    } else if (opts.linkDirectoryFilter == "illustration") {
      linkDirectory.setTypeFilter(xanadu::LinkType::Illustration);
    } else if (opts.linkDirectoryFilter == "disagreement") {
      linkDirectory.setTypeFilter(xanadu::LinkType::Disagreement);
    }
  }
  if (!opts.linkDirectoryBalance.empty()) {
    if (opts.linkDirectoryBalance == "1:1") {
      linkDirectory.setBalanceFilter(xanadu::ui::BalanceFilter::OneToOne);
    } else if (opts.linkDirectoryBalance == "1:N") {
      linkDirectory.setBalanceFilter(xanadu::ui::BalanceFilter::OneToMany);
    } else if (opts.linkDirectoryBalance == "N:M") {
      linkDirectory.setBalanceFilter(xanadu::ui::BalanceFilter::ManyToMany);
    }
  }
  if (opts.linkDirectoryAdvanced) {
    linkDirectory.setAdvancedPrimediaOpen(true);
  }
  if (opts.linkDirectoryVisible || opts.linkDirectoryDrawer) {
    linkDirectory.setVisible(true);
  }
  const auto selectedPair = [&linkContext](const RenderState &rState,
                                           const auto &cellPoint)
      -> std::optional<xanadu::LinkPanelOverlay::AnchorPair> {
    const auto selected = linkContext.selection();
    if (!selected || !selected->occurrences) return std::nullopt;
    xanadu::LinkPanelOverlay::AnchorPair points;
    for (const auto side : {xanadu::LinkSide::Left, xanadu::LinkSide::Right}) {
      const auto &cursor = selected->cursor(side);
      if (!cursor.member || !cursor.occurrence) return std::nullopt;
      const auto &members = selected->occurrences->members(side);
      if (*cursor.member >= members.size() ||
          *cursor.occurrence >= members[*cursor.member].occurrences.size()) {
        return std::nullopt;
      }
      const auto &site =
          members[*cursor.member].occurrences[*cursor.occurrence].site;
      const auto point = std::visit(
          [&]<typename Site>(const Site &at) -> std::optional<glm::vec3> {
            if constexpr (std::is_same_v<Site, xanadu::CellSite>) {
              return cellPoint(at);
            } else {
              const auto view = linkContext.viewIndexOf(at);
              if (!view || *view >= rState.docs.size() || !rState.docs[*view])
                return std::nullopt;
              const auto &doc  = *rState.docs[*view];
              const auto start = doc.anchorFor(at.range.start);
              if (!start) return std::nullopt;
              const auto first = doc.worldPoint(*start);
              if (!first) return std::nullopt;
              if (at.range.end > at.range.start + 1) {
                if (const auto last = doc.anchorFor(at.range.end - 1)) {
                  if (const auto end = doc.worldPoint(*last)) {
                    return 0.5F * (*first + *end);
                  }
                }
              }
              return first;
            }
          },
          site);
      if (!point) return std::nullopt;
      points[side == xanadu::LinkSide::Left ? 0 : 1] = *point;
    }
    return points;
  };
  linkPanel.setAnchorResolver([selectedPair](const RenderState &rState) {
    return selectedPair(
        rState, [](const xanadu::CellSite &) -> std::optional<glm::vec3> {
          return std::nullopt;
        });
  });
  // Preview changes cursors and markings; explicit entry owns composition.

  xanadu::OverviewOverlay overview(state);
  const auto chosenPlaces = [&linkContext](const RenderState &rState,
                                           std::vector<glm::vec3> &out) {
    const auto selected = linkContext.selection();
    if (!selected || !selected->occurrences) {
      return;
    }
    for (const auto side : {xanadu::LinkSide::Left, xanadu::LinkSide::Right}) {
      const auto &cursor = selected->cursor(side);
      if (!cursor.member || !cursor.occurrence) {
        continue;
      }
      const auto &site = selected->occurrences->members(side)[*cursor.member]
                             .occurrences[*cursor.occurrence]
                             .site;
      const auto *const at = std::get_if<xanadu::DocumentSite>(&site);
      const auto view      = at ? linkContext.viewIndexOf(*at) : std::nullopt;
      if (!view || *view >= rState.docs.size() || !rState.docs[*view]) {
        continue;
      }
      const auto &doc = *rState.docs[*view];
      if (const auto anchor = doc.anchorFor(at->range.start)) {
        if (const auto point =
                doc.worldPoint(anchor->pageIndex, anchor->x, anchor->y)) {
          out.push_back(*point);
        }
      }
    }
  };
  overview.setMarkSource(chosenPlaces,
                         [&linkContext] { return linkContext.revision(); });
  satelloidOverlay.setLinkContext(&linkContext);

  // 5. Zigzag presentation & BridgeCoordinator
  auto zigzagPresentation = std::make_shared<zigzag::ZigzagVisualizer>("");
  auto &bridgeStore       = session->store(0);
  zigzagPresentation->bindXanaduStore(bridgeStore,
                                      bridgeStore.primaryCurrentVersion());
  const auto initialLayout = xanadu::LayoutConfig::fromStore(
      session->systemStore(xanadu::SystemDocKind::Layout));
  zigzagPresentation->setPresentationConfig(initialLayout.zigzag);
  if (auto vHost = zigzagPresentation->vortexHost()) {
    // The application's own action catalogs, through the public installer
    // (module ABI §13.4).
    installXuzzModules(vHost->stdlib());
    vHost->loadConfigFromStore(
        session->systemStore(xanadu::SystemDocKind::Settings));
    vHost->loadMacrosFromStore(
        session->systemStore(xanadu::SystemDocKind::Keymap));
  }
  zigzagPresentation->setPresentationTransformResolver(
      [&views] { return views.presentationTransform(); });
  // The slice alone draws no card under the minimap.
  zigzagPresentation->setKeepClearResolver(
      [&overview](const gleditor::ui::UiMetrics &metrics) {
        std::vector<gleditor::ui::Rect> out;
        if (const auto bounds = overview.occupiedBounds(metrics))
          out.push_back(*bounds);
        return out;
      });

  // A projected source becomes the slice view: the contributor owns the
  // session and re-adopts it into the visualizer whenever the source
  // moves (refreshIfChanged at the frame's quiesced point).
  /// Where the picker opens: the lens's own directory, the last
  /// pick's parent, else the cwd.
  std::optional<fs::path> lensPickerDir;
  std::unique_ptr<LensSurfaceContributor> lensSurface;
  if (!opts.lensPath.empty()) {
    auto lens = zigzag::openLensUri(opts.lensPath);
    if (!lens) {
      std::cerr << "Error: " << lens.error() << "\n";
      return 1;
    }
    // sql: browse/query args drive the lens before the session wraps it.
    if (auto *sqlLens = dynamic_cast<zigzag::SqlLens *>(lens->get());
        sqlLens != nullptr) {
      if (!opts.sqlBrowse.empty()) {
        if (const auto r = sqlLens->browse(opts.sqlBrowse); !r) {
          std::cerr << "Error: browse: " << r.error() << "\n";
          return 1;
        }
      }
      if (!opts.sqlQuery.empty()) {
        if (const auto r = sqlLens->query(opts.sqlQuery, {}); !r) {
          std::cerr << "Error: query: " << r.error() << "\n";
          return 1;
        }
      }
    }
    lensSurface = std::make_unique<LensSurfaceContributor>(
        std::move(*lens), *zigzagPresentation, opts.lensPath,
        session->store(0));
    // The picker starts in the open source's own directory: a file
    // source's parent, a directory source itself.
    if (const fs::path src{opts.lensPath}; std::filesystem::exists(src)) {
      lensPickerDir = std::filesystem::is_directory(src)
                          ? src
                          : (src.has_parent_path() ? src.parent_path() : src);
    }
  }

  // The browse-to-open picker (lens.open-source): a modal FocusScope that
  // projects a directory into the same slice view the lens surface adopts
  // into. The object lingers after it finishes -- its pick/cancel handlers
  // run inside its own keyPressed, so destroying it there is deleting
  // `this`; the next gesture replaces it, and its scope registration is
  // what actually comes down on finish.
  std::unique_ptr<xanadu::ui::LensFilePicker> lensPicker;
  gleditor::ui::FocusManager::ScopeHandle lensPickerScope;

  xanadu::BridgeCoordinator bridgeCoordinator(links, renderer,
                                              *state->accessibility);
  bridgeCoordinator.connectSatelloidNavigation(satelloidOverlay);
  bridgeCoordinator.setDocumentFocusHandler(
      [&views, &linkContext, &renderer,
       &session](const zigzag::CellRef cell,
                 const std::span<const xanadu::PrimediaSpan> content) {
        std::vector<xanadu::PrimediaSpan> spans(content.begin(), content.end());
        renderer->runWithState(
            [&views, &linkContext, &session, cell,
             spans = std::move(spans)](RenderState &) mutable {
              // Activating a cell that holds one of the selected link's
              // members is choosing that member, the same gesture as picking
              // it in text; any other cell still jumps to where its content
              // is open.
              const auto selected = linkContext.selection();
              if (selected && selected->occurrences) {
                std::uint32_t length = 0;
                for (const auto &span : spans) {
                  length += static_cast<std::uint32_t>(span.length);
                }
                const auto &primary = session->store();
                const xanadu::OccurrenceSite whole =
                    xanadu::CellSite{.store   = primary.documentId(),
                                     .version = primary.primaryCurrentVersion(),
                                     .cell    = cell,
                                     .range   = {.start = 0, .end = length}};
                const auto holds = [&](const xanadu::LinkMember &member) {
                  return std::ranges::any_of(
                      member.occurrences, [&](const xanadu::Occurrence &o) {
                        const auto *const at =
                            std::get_if<xanadu::CellSite>(&o.site);
                        return nullptr != at && at->cell == cell;
                      });
                };
                if (std::ranges::any_of(selected->occurrences->left, holds) ||
                    std::ranges::any_of(selected->occurrences->right, holds)) {
                  std::ignore = linkContext.execute(
                      xanadu::commandForPick(selected->key, whole));
                  return;
                }
              }
              views.focusContent(std::move(spans));
            });
      });

  const auto showZigzagFocus = [&zigzagPresentation, &views, &links, &state] {
    const auto target = zigzagPresentation->focusCell();
    if (!target) return;
    views.cancelReadingFrame();
    views.placeCameraWhenReady([&zigzagPresentation, &views, &links, &state,
                                target, frames = 0]() mutable {
      if (zigzagPresentation->focusCell() != target) return true;
      if (++frames < 2) return false;
      const auto anchor = zigzagPresentation->cellAnchor(*target);
      if (!anchor) return false;
      std::scoped_lock locker(state->view);
      auto &camera = state->view;
      links.releaseCamera();
      camera.pos.x = anchor->position.x;
      camera.pos.y = anchor->position.y;
      if (const auto distance = xanadu::readableCameraDistance(
              anchor->lineHeight, static_cast<float>(camera.screenHeight),
              camera.fov,
              zigzagPresentation->presentationConfig().minReadableTextPx))
        camera.pos.z = anchor->position.z + *distance;
      views.cancelReadingFrame();
      return frames >= 5;
    });
  };

  bridgeCoordinator.attach(*zigzagPresentation);
  linkContext.setManifold(bridgeCoordinator.manifold(), 0,
                          session->store().primaryCurrentVersion());
  linkContext.setFocusCell(
      [&bridgeCoordinator, &keyboardPane,
       &showZigzagFocus](const zigzag::CellRef cell, xanadu::Extent) {
        bridgeCoordinator.onDocumentLinkActivated(cell);
        keyboardPane.enterZigzag();
        showZigzagFocus();
      });
  linkContext.setCellFocusQuery(
      [&zigzagPresentation]() -> std::optional<zigzag::CellRef> {
        return zigzagPresentation->focusCell();
      });

  std::size_t zigzagStoreIndex = 0;
  std::unordered_map<std::size_t, xanadu::MicroversionId> sliceHeads;
  satelloidOverlay.setSiteFilter(
      [&session, &zigzagStoreIndex](const xanadu::CellSite &site) {
        return site.store == session->store(zigzagStoreIndex).documentId();
      });
  satelloidOverlay.setAnchorResolver(
      [zigzagPresentation](const zigzag::CellRef cell) {
        if (const auto anchor = zigzagPresentation->cellAnchor(cell)) {
          return std::optional{anchor->position};
        }
        return zigzagPresentation->focusCentre();
      });
  satelloidOverlay.setNeighborhoodResolver([zigzagPresentation](
                                               const zigzag::CellRef root) {
    std::vector<xanadu::SatelloidNeighbor> out;
    const auto &manifold = zigzagPresentation->manifold();
    const auto *store    = zigzagPresentation->store();
    if (!store || !manifold.contains(root)) return out;
    out.push_back({root, manifold.textOf(root, *store), {}, 0});
    const auto &view = zigzagPresentation->currentView();
    const std::array<std::string, 3> names{view.x_dimension, view.y_dimension,
                                           view.z_dimension};
    const std::array<glm::vec2, 3> axes{glm::vec2{1.0F, 0.0F},
                                        glm::vec2{-0.5F, 0.866F},
                                        glm::vec2{-0.5F, -0.866F}};
    const auto radius = std::max(1, zigzagPresentation->cellRadius());
    for (std::size_t axis = 0; axis < names.size(); ++axis) {
      const auto dim = manifold.dimensionNamed(names[axis], *store);
      if (!dim) continue;
      for (const auto direction :
           {zigzag::DimVector::NEG, zigzag::DimVector::POS}) {
        std::optional<zigzag::CellRef> cell = root;
        const float sign = direction == zigzag::DimVector::POS ? 1.0F : -1.0F;
        for (int depth = 1; depth <= radius; ++depth) {
          cell = manifold.linked(*cell, *dim, direction);
          if (!cell || *cell == root) break;
          out.push_back({*cell, manifold.textOf(*cell, *store),
                         axes[axis] * sign * static_cast<float>(depth),
                         static_cast<std::uint32_t>(depth)});
        }
      }
    }
    return out;
  });
  satelloidOverlay.setNeighborhoodRevision(
      [zigzagPresentation] { return zigzagPresentation->bridgeRevision(); });
  satelloidOverlay.setAxisNameResolver([zigzagPresentation] {
    return zigzagPresentation->currentView().x_dimension;
  });
  zigzagPresentation->setExternInspector(
      [&session, &zigzagStoreIndex](const zigzag::CellRef cell) {
        const auto &local = session->store(zigzagStoreIndex);
        const auto target = local.externTarget(cell);
        if (!target) return std::string{" [unreadable foreign target]"};
        const auto *record = local.scrollRegistry().recordForId(target->scroll);
        if (!record) return std::string{" [unregistered foreign scroll]"};
        for (std::size_t i = 0; i < session->storeCount(); ++i) {
          const auto &foreign = session->store(i);
          if (foreign.documentId().str() != record->globalKey) continue;
          const auto folded = foreign.rebuildManifold(foreign.latest());
          const auto found =
              xanadu::resolveLocalExternCell(local, cell, foreign, &folded);
          if (!found.isResolved()) {
            return std::string{" [foreign target absent]"};
          }
          const auto foundCell = *found.cell;
          return std::format(" [resolved in store {} cell #{}: {}]", i,
                             foundCell, folded.textOf(foundCell, foreign));
        }
        return std::string{" [foreign slice not loaded]"};
      });

  const auto bindZigzag = [&session, &zigzagPresentation, &linkContext,
                           &bridgeCoordinator, &views, &map, &zigzagStoreIndex,
                           &sliceHeads, &lensSurface](
                              RenderState &rState, const std::size_t storeIndex,
                              const xanadu::MicroversionId &version) {
    if (!zigzagPresentation->sliceHead().isZero()) {
      sliceHeads[zigzagStoreIndex] = zigzagPresentation->sliceHead();
    }
    // While a lens surface owns the view -- or the picker's transient
    // document does under suspendView -- a store rebind would clobber
    // what is showing: the pane keeps the adopted projection. The
    // bookkeeping below still runs so the next real store view lands
    // correctly.
    if (lensSurface == nullptr) {
      zigzagPresentation->bindXanaduStore(session->store(storeIndex), version);
    }
    zigzagStoreIndex       = storeIndex;
    sliceHeads[storeIndex] = version;
    map.setStoreIndex(storeIndex);
    map.setCurrent(version);
    linkContext.setManifold(bridgeCoordinator.manifold(), storeIndex, version);
    bridgeCoordinator.synchronize();
    const auto &open = session->views();
    for (std::size_t i = 0; i < open.size() && i < rState.docs.size(); ++i) {
      if (open[i].storeIndex == storeIndex) {
        views.anchorPresentation(rState.docs[i]);
        break;
      }
    }
  };

  const auto pairedDocument =
      [&renderer, docSwitcher, &session,
       &zigzagStoreIndex]() -> std::optional<std::uint32_t> {
    const auto *caret = renderer->editCaret();
    const auto index  = caret && caret->active()
                            ? std::optional{caret->documentIndex()}
                            : docSwitcher->activeDocIndex();
    if (!index || *index >= session->views().size() ||
        session->views()[*index].storeIndex != zigzagStoreIndex) {
      return std::nullopt;
    }
    return *index;
  };
  session->setAuthoredCommitHandler(
      [zigzagPresentation, &pairedDocument, &zigzagStoreIndex, &sliceHeads,
       &map, &linkContext, &bridgeCoordinator](
          const std::uint32_t doc, const std::size_t storeIndex,
          const xanadu::MicroversionId &parent,
          const xanadu::MicroversionId &head) {
        if (storeIndex != zigzagStoreIndex || pairedDocument() != doc ||
            !zigzagPresentation->advanceEditingHead(parent, head)) {
          return;
        }
        sliceHeads[storeIndex] = head;
        map.setCurrent(head);
        linkContext.setManifold(bridgeCoordinator.manifold(), storeIndex, head);
        bridgeCoordinator.synchronize();
      });
  zigzagPresentation->setAuthoredCommitHandler(
      [&session, &pairedDocument, &zigzagStoreIndex, &sliceHeads, &map,
       &linkContext, &bridgeCoordinator](const xanadu::MicroversionId &parent,
                                         const xanadu::MicroversionId &head) {
        if (const auto doc = pairedDocument()) {
          std::ignore = session->advanceViewAfterCommit(*doc, parent, head);
        }
        sliceHeads[zigzagStoreIndex] = head;
        map.setCurrent(head);
        linkContext.setManifold(bridgeCoordinator.manifold(), zigzagStoreIndex,
                                head);
        bridgeCoordinator.synchronize();
      });

  views.documentActivated = [&session, &bindZigzag, &keyboardPane](
                                RenderState &rState, std::uint32_t docIndex) {
    if (docIndex >= session->views().size()) return;
    keyboardPane.leaveZigzag(false);
    const auto &view = session->views()[docIndex];
    if (!session->store(view.storeIndex).homeCell()) return;
    bindZigzag(rState, view.storeIndex, view.version);
  };
  docSwitcher->setSelectHandler(
      [&views](std::uint32_t docIndex) { views.selectDoc(docIndex); });

  overview.setMarkSource(
      [chosenPlaces, &zigzagPresentation](const RenderState &rState,
                                          std::vector<glm::vec3> &out) {
        chosenPlaces(rState, out);
        if (const auto centre = zigzagPresentation->focusCentre()) {
          out.push_back(*centre);
        }
      },
      [&linkContext, &zigzagPresentation] {
        return linkContext.revision() + zigzagPresentation->bridgeRevision();
      });

  linkPanel.setCellHighlighter(
      [&zigzagPresentation](std::vector<xanadu::CellHighlight> highlights,
                            const std::uint32_t border) {
        zigzagPresentation->setCellHighlights(std::move(highlights), border);
      });
  linkPanel.setAnchorResolver([selectedPair, &linkContext, &zigzagPresentation,
                               &session,
                               &zigzagStoreIndex](const RenderState &rState) {
    std::optional<zigzag::CellRef> preview;
    const auto selected = linkContext.selection();
    if (selected && selected->occurrences) {
      for (const auto side :
           {selected->active, xanadu::opposite(selected->active)}) {
        const auto &cursor = selected->cursor(side);
        if (!cursor.member || !cursor.occurrence) continue;
        const auto &members = selected->occurrences->members(side);
        if (*cursor.member >= members.size() ||
            *cursor.occurrence >= members[*cursor.member].occurrences.size())
          continue;
        const auto &site =
            members[*cursor.member].occurrences[*cursor.occurrence].site;
        const auto *cell = std::get_if<xanadu::CellSite>(&site);
        if (cell &&
            cell->store == session->store(zigzagStoreIndex).documentId()) {
          preview = cell->cell;
          break;
        }
      }
    }
    zigzagPresentation->setPreviewCell(preview);
    return selectedPair(
        rState, [&](const xanadu::CellSite &at) -> std::optional<glm::vec3> {
          if (at.store != session->store(zigzagStoreIndex).documentId()) {
            return std::nullopt;
          }
          const auto anchor = zigzagPresentation->cellAnchor(at.cell);
          return anchor ? std::optional{anchor->position} : std::nullopt;
        });
  });

  bridgeCoordinator.applyConfig(initialLayout.bridge);

  // 6. ViewCoordinator (Unified, XanadocOnly, ZigzagOnly)
  ViewCoordinator viewCoordinator(views, zigzagPresentation, bridgeCoordinator,
                                  satelloidOverlay, renderer, state);
  viewCoordinator.setModeChangedHandler(
      [&keyboardPane, &showZigzagFocus](const ViewMode mode) {
        if (mode == ViewMode::ZigzagOnly) {
          keyboardPane.enterZigzag();
          showZigzagFocus();
        } else if (mode == ViewMode::XanadocOnly) {
          keyboardPane.leaveZigzag(true);
        }
      });
  viewCoordinator.setViewMode(opts.viewMode, opts.viewModeChosen);
  views.cellSourceEntry =
      [&bindZigzag, zigzagPresentation, &keyboardPane, &viewCoordinator,
       &showZigzagFocus](RenderState &rState, const std::size_t index,
                         const xanadu::CellSite &site) {
        keyboardPane.enterZigzag();
        bindZigzag(rState, index, site.version);
        if (viewCoordinator.viewMode() == ViewMode::XanadocOnly)
          viewCoordinator.setViewMode(ViewMode::Unified, false);
        zigzagPresentation->focusCell(site.cell);
        showZigzagFocus();
      };
  linkContext.setCellEntryHandler(views.cellSourceEntry);
  linkContext.setFocusCell(
      [&bridgeCoordinator, &keyboardPane, &showZigzagFocus,
       &viewCoordinator](const zigzag::CellRef cell, xanadu::Extent) {
        if (viewCoordinator.viewMode() == ViewMode::XanadocOnly)
          viewCoordinator.setViewMode(ViewMode::Unified, false);
        bridgeCoordinator.onDocumentLinkActivated(cell);
        keyboardPane.enterZigzag();
        showZigzagFocus();
      });

  links.setOpener([&views](const xanadu::MicroversionId &version) {
    views.showAlongside(version);
  });
  links.setMediaRectResolver(
      [&images, &views,
       &session](const Doc &doc, const std::size_t storeIndex,
                 const xanadu::MicroversionId &version,
                 const std::uint32_t docOffset) -> std::optional<Doc::Anchor> {
        const auto spans = session->mediaSpansFor(version, storeIndex);
        for (const auto &mSpan : spans) {
          if (docOffset < mSpan.docOffset || docOffset >= mSpan.docOffset + 3) {
            continue;
          }
          if (mSpan.isImage) {
            return images.rectFor(doc, mSpan.docOffset);
          }
          return views.widgetRectFor(doc, mSpan.docOffset);
        }
        return std::nullopt;
      });

  xanadu::BranchConvergenceOverlay convergenceOverlay(&session->store(0));
  convergenceOverlay.setViews(&views);
  convergenceOverlay.setHypertimeGraph(&map);
  convergenceOverlay.setLinkBeams(&links);
  convergenceOverlay.setSession(session.get());
  convergenceOverlay.setRenderer(renderer);
  if (auto vHost = zigzagPresentation->vortexHost()) {
    convergenceOverlay.bindVortexHost(*vHost);
  }
  if (session->store(0).currentVersions().size() > 1) {
    convergenceOverlay.detectConcurrentEdits();
  }

  renderer->addSpanDecorator(session.get());
  renderer->addFrameContributor(docSwitcher.get());
  renderer->addFrameContributor(&map);
  renderer->addFrameContributor(&links);
  renderer->addFrameContributor(&tenuousTetherOverlay);
  renderer->addFrameContributor(&satelloidOverlay);
  renderer->addPickObserver(&satelloidOverlay);
  renderer->addFrameContributor(&wireframeHullOverlay);
  renderer->addFrameContributor(&images);
  renderer->addFrameContributor(&views);
  renderer->addSpanDecorator(&linkPanel);
  renderer->addPickObserver(&linkPanel);
  renderer->addFrameContributor(&overview);
  renderer->addPickObserver(&overview);
  // Link choices must remain above the overview at large UI scales.
  renderer->addFrameContributor(&linkPanel);
  renderer->addFrameContributor(&linkDirectory);
  renderer->addPickObserver(&linkDirectory);
  renderer->addFrameContributor(radialMenu.get());
  renderer->addFrameContributor(&publishForm);
  renderer->addFrameContributor(&pouchDrawer);
  renderer->addFrameContributor(&kineticTetherOverlay);
  renderer->addFrameContributor(&swarmTelescope);
  renderer->addFrameContributor(&quotationOverlay);
  renderer->addFrameContributor(&storeObjectManager);
  renderer->addFrameContributor(&evidenceCasePanel);
  renderer->addFrameContributor(&convergenceOverlay);
  renderer->addPickObserver(&convergenceOverlay);
  renderer->addSpanDecorator(&convergenceOverlay);
  if (lensSurface) {
    renderer->addFrameContributor(lensSurface.get());
  }

  state->accessibility->addSource(docSwitcher.get());
  state->accessibility->addSource(&links);
  state->accessibility->addSource(&satelloidOverlay);
  state->accessibility->addSource(&kineticTetherOverlay);
  state->accessibility->addSource(&wireframeHullOverlay);
  state->accessibility->addSource(&linkPanel);
  state->accessibility->addSource(&linkDirectory);
  state->accessibility->addSource(&overview);
  state->accessibility->addSource(&map);
  state->accessibility->addSource(&publishForm);
  state->accessibility->addSource(&quotationOverlay);
  state->accessibility->addSource(radialMenu.get());
  state->accessibility->addSource(&pouchDrawer);
  state->accessibility->addSource(&storeObjectManager);
  state->accessibility->addSource(&evidenceCasePanel);
  state->accessibility->addSource(&swarmTelescope);
  state->accessibility->addSource(&convergenceOverlay);
  state->accessibility->setToolkit("xuzz", TOSTRING(GLEDITOR_VERSION));

  const auto mapViewIndex = [&session, &renderer,
                             &map]() -> std::optional<std::size_t> {
    if (const auto *caret = renderer->editCaret(); caret && caret->active()) {
      const auto index = caret->documentIndex();
      if (index < session->views().size() &&
          session->views()[index].storeIndex == map.storeIndex())
        return index;
    }
    for (std::size_t i = 0; i < session->views().size(); ++i) {
      if (session->views()[i].storeIndex == map.storeIndex()) return i;
    }
    return std::nullopt;
  };
  const auto showMapVersion = [&views, &map, &renderer, &session, &bindZigzag,
                               &mapViewIndex](
                                  const xanadu::MicroversionId &id) {
    const auto storeIndex = map.storeIndex();
    const auto *caret     = renderer->editCaret();
    const auto previous   = caret && caret->active() ? caret->byteOffset() : 0U;
    const auto index      = mapViewIndex();
    const auto selection  = index ? session->views()[*index].selection
                                  : xanadu::XanadocSelection::automatic();
    const auto length = session->store(storeIndex).textOf(id, selection).size();
    views.showOnly(id, storeIndex, selection);
    renderer->runWithState([&renderer, at = std::min<std::size_t>(
                                           previous, length)](RenderState &) {
      if (auto *next = renderer->editCaret()) {
        next->placeAt(0, static_cast<std::uint32_t>(at));
      }
    });
    renderer->runWithState([&bindZigzag, storeIndex, id](RenderState &rState) {
      bindZigzag(rState, storeIndex, id);
    });
  };
  map.setGoer(showMapVersion);
  map.setScrubHandler(showMapVersion);
  map.setCompareHandler([&views, &session, &renderer, &map, &links, &bindZigzag,
                         zigzagPresentation, &state, &keyboardPane,
                         &mapViewIndex](
                            const std::vector<xanadu::MicroversionId> &vers) {
    if (vers.empty()) return;
    GLEDITOR_LOG_DEBUG("xuzz.diff", "opening {} compared versions",
                       vers.size());
    const auto storeIndex = map.storeIndex();
    const auto index      = mapViewIndex();
    const auto selection  = index ? session->views()[*index].selection
                                  : xanadu::XanadocSelection::automatic();
    const auto diff  = session->store(storeIndex).diffVersions(vers, selection);
    const auto count = session->views().size();
    for (std::size_t i = 0; i < count; i++) {
      renderer->push(RenderItemCloseDoc());
    }
    renderer->runWithState(
        [&session](RenderState &) { session->clearViews(); });
    for (const auto &v : vers) {
      views.showAlongside(v, 0.0F, storeIndex, selection);
    }
    const auto viewIndex = vers.size() - 1;
    const auto &baseline = diff.versions.front().text;
    const auto &chosen   = diff.versions.back().text;
    const auto mismatch  = std::ranges::mismatch(baseline, chosen);
    auto changeAt =
        static_cast<std::uint32_t>(std::distance(chosen.begin(), mismatch.in2));
    const auto &spans = diff.versions.back().spans;
    const auto unique = std::ranges::find_if(spans, [](const auto &span) {
      return span.kind == xanadu::DiffKind::Unique;
    });
    if (unique != spans.end()) changeAt = unique->offset;

    const auto baselineSlice =
        session->store(storeIndex).rebuildManifold(vers.front());
    const auto &changedCells = diff.versions.back().changedCells;
    const auto freshCell     = std::ranges::find_if(
        changedCells, [&baselineSlice](const zigzag::CellRef cell) {
          return !baselineSlice.contains(cell);
        });
    const std::optional<zigzag::CellRef> changedCell =
        changedCells.empty() ? std::nullopt
                             : std::optional{freshCell != changedCells.end()
                                                 ? *freshCell
                                                 : changedCells.front()};
    const bool focusSlice =
        zigzagPresentation->presentationVisible() && changedCell;

    renderer->runWithState([&views, &renderer, viewIndex, changeAt, &bindZigzag,
                            zigzagPresentation, &state, &keyboardPane, &links,
                            focusSlice, changedCell, storeIndex,
                            target = vers.back()](RenderState &rState) {
      if (viewIndex < rState.docs.size() && rState.docs[viewIndex]) {
        if (auto *caret = renderer->editCaret()) {
          caret->placeAt(static_cast<std::uint32_t>(viewIndex), changeAt);
        }
        if (!focusSlice) {
          const std::weak_ptr<Doc> document = rState.docs[viewIndex];
          views.placeCameraWhenReady([&views, document, changeAt] {
            const auto ready = document.lock();
            if (!ready) return true;
            if (!ready->anchorFor(changeAt)) return false;
            views.keepInView(*ready, changeAt);
            return true;
          });
        }
      }
      if (focusSlice) {
        keyboardPane.leaveZigzag(false);
        bindZigzag(rState, storeIndex, target);
        zigzagPresentation->focusCell(changedCell);
        views.cancelReadingFrame();
        views.placeCameraWhenReady([&views, &links, zigzagPresentation, &state,
                                    changedCell, placedFrames = 0]() mutable {
          if (!views.presentationTransform() || ++placedFrames < 2) {
            return false;
          }
          const auto anchor = zigzagPresentation->cellAnchor(*changedCell);
          if (!anchor) return false;
          std::scoped_lock locker(state->view);
          auto &camera = state->view;
          links.releaseCamera();
          camera.pos.x = anchor->position.x;
          camera.pos.y = anchor->position.y;
          if (const auto distance = xanadu::readableCameraDistance(
                  anchor->lineHeight, static_cast<float>(camera.screenHeight),
                  camera.fov,
                  zigzagPresentation->presentationConfig().minReadableTextPx)) {
            camera.pos.z = anchor->position.z + *distance;
          }
          views.cancelReadingFrame();
          constexpr int kScaleSettlingFrames = 5;
          return placedFrames >= kScaleSettlingFrames;
        });
      }
    });
  });
  map.setOnionSkinHandler([&views, &session, &renderer, &map, &mapViewIndex](
                              const std::vector<xanadu::MicroversionId> &vers) {
    const auto count = session->views().size();
    for (std::size_t i = 0; i < count; i++) {
      renderer->push(RenderItemCloseDoc());
    }
    const auto index     = mapViewIndex();
    const auto selection = index ? session->views()[*index].selection
                                 : xanadu::XanadocSelection::automatic();
    renderer->runWithState(
        [&session](RenderState &) { session->clearViews(); });
    for (const auto &v : vers) {
      views.showAlongside(v, 0.0F, map.storeIndex(), selection);
    }
    views.setOnionSkin(true);
  });
  map.setQuoteHandler([&session, &views, &map,
                       &mapViewIndex](const xanadu::MicroversionId &srcVer,
                                      const std::uint32_t srcAt,
                                      const std::uint32_t srcLen) {
    const auto index = mapViewIndex();
    if (!index) return;
    const auto context = session->authoringContextForView(*index);
    if (!context) return;
    const auto selection = session->views()[*index].selection;
    auto version         = session->views()[*index].version;
    auto &store          = session->store(map.storeIndex());
    auto at =
        static_cast<std::uint32_t>(store.textOf(version, selection).size());
    const auto spans = store.rebuild(srcVer, selection).spansFor(srcAt, srcLen);
    for (const auto &span : spans) {
      version = store.insertSpan(version, at, span, *context);
      at += span.length;
    }
    views.showOnly(version, map.storeIndex(), selection);
  });
  struct AnnotationDestination {
    std::size_t store;
    xanadu::MicroversionId parent;
    std::optional<zigzag::CellRef> cell;
  };
  std::optional<AnnotationDestination> annotationDestination;
  map.setOpenedHandler([&renderer, &annotationDestination, &zigzagStoreIndex,
                        zigzagPresentation] {
    renderer->runWithState([&annotationDestination, &zigzagStoreIndex,
                            zigzagPresentation](RenderState &) {
      annotationDestination = AnnotationDestination{
          zigzagStoreIndex, zigzagPresentation->sliceHead(),
          zigzagPresentation->focusCell()};
    });
  });
  map.setAnnotateHandler(
      [&map, &publishForm, &session, &renderer, &bindZigzag,
       &annotationDestination, &pairedDocument,
       zigzagPresentation](const xanadu::MicroversionId &target) {
        if (!annotationDestination || !annotationDestination->cell ||
            map.storeIndex() != annotationDestination->store || target.isZero())
          return;
        auto &store = session->store(annotationDestination->store);
        if (!store.getOp(target)) return;
        const auto [index, parent, focus] = *annotationDestination;
        const auto anchorCell             = *focus;
        gleditor::Form::Field note;
        note.label    = "Annotation";
        note.hint     = "Note attached to the selected OSMIC operation";
        note.required = true;
        publishForm.open(
            "Annotate operation " + target.str(),
            std::format("Place its handle after cell #{} on d.1 at version {}",
                        anchorCell, parent.str()),
            {note},
            [&session, &renderer, &bindZigzag, &map, zigzagPresentation, target,
             anchorCell, index, &pairedDocument,
             parent](const std::vector<gleditor::Form::Field> &answers) {
              if (answers.empty() || answers.front().answer().empty()) return;
              renderer->runWithState(
                  [&session, &bindZigzag, &map, zigzagPresentation, target,
                   anchorCell, index, parent, &pairedDocument,
                   note = answers.front().answer()](RenderState &rState) {
                    auto &store         = session->store(index);
                    auto head           = store.annotateVersion(parent, target,
                                                                {.description = note});
                    auto folded         = store.rebuildManifold(head);
                    const auto targetOp = store.segmentedOps().indexOf(target);
                    if (!targetOp || *targetOp == 0) return;
                    const auto handle = folded.findOpHandle(*targetOp);
                    const auto dim    = folded.dimensionNamed("d.1", store);
                    const auto home   = folded.home();
                    if (!handle || !dim || !home) return;
                    const auto anchor =
                        folded.contains(anchorCell) ? anchorCell : *home;
                    const auto next =
                        folded.linked(anchor, *dim, zigzag::DimVector::POS);
                    head = store.setLink(head, anchor, *dim,
                                         zigzag::DimVector::POS, *handle);
                    if (next && *next != *handle) {
                      folded = store.rebuildManifold(head);
                      head   = store.setLink(head, *handle, *dim,
                                             zigzag::DimVector::POS, *next);
                    }
                    if (const auto doc = pairedDocument())
                      std::ignore = session->advanceViewAfterCommit(
                          *doc, session->views()[*doc].version, head);
                    bindZigzag(rState, index, head);
                    zigzagPresentation->focusCell(*handle);
                    map.invalidate();
                    session->save(index);
                  });
            });
      });

  // Handles are destroyed before the scopes they register.
  std::vector<gleditor::ui::FocusManager::ScopeHandle> modalScopes;
  for (gleditor::ui::FocusScope *scope :
       std::initializer_list<gleditor::ui::FocusScope *>{
           zigzagPresentation.get(), &swarmTelescope, &publishForm,
           &quotationOverlay, &storeObjectManager, &pouchDrawer, &map,
           radialMenu.get(), &evidenceCasePanel}) {
    modalScopes.push_back(state->focusManager.registerScope(
        *scope, {.allowedCommands = {"quit", "std:xuzz/quit"}}));
  }

  renderer->addPickObserver(docSwitcher.get());
  renderer->addPickObserver(&links);
  renderer->addPickObserver(radialMenu.get());
  renderer->addPickObserver(&map);
  renderer->addPickObserver(&pouchDrawer);
  renderer->addPickObserver(&swarmTelescope);
  renderer->addPickObserver(&quotationOverlay);
  renderer->addPickObserver(&storeObjectManager);
  renderer->addPickObserver(&evidenceCasePanel);

  state->pressOnSelection = [&kineticTetherEngine, &session, renderer,
                             state](const std::uint32_t docIdx,
                                    const std::uint32_t /*offset*/,
                                    const int mx, const int my) {
    const auto *const caret = renderer->editCaret();
    if (nullptr == caret || docIdx >= session->views().size()) {
      return false;
    }
    session->flushUncommitted(docIdx);
    const auto selStart  = caret->selectionStart();
    const auto selEnd    = caret->selectionEnd();
    const auto &openView = session->views()[docIdx];
    const auto &st       = session->store(openView.storeIndex);
    const auto spans     = st.rebuild(openView.version, openView.selection)
                           .spansFor(selStart, selEnd - selStart);
    if (spans.empty()) {
      return false;
    }
    const auto text    = st.textOf(openView.version, openView.selection);
    const auto screenX = static_cast<float>(mx);
    const auto screenY = static_cast<float>(state->view.screenHeight - my);
    kineticTetherEngine.startDrag(
        xanadu::TetherPayload{
            .spans            = spans,
            .previewText      = selStart < text.size()
                                    ? text.substr(selStart, selEnd - selStart)
                                    : std::string{},
            .originVersion    = openView.version,
            .originDocIndex   = docIdx,
            .originCharStart  = selStart,
            .originCharEnd    = selEnd,
            .originScreenPos  = glm::vec2(screenX, screenY),
            .originKind       = xanadu::PouchOriginKind::Document,
            .originCell       = 0,
            .originSliceIndex = 0,
            .originRankCoord  = {},
            .originOpRef      = std::nullopt,
            .originDocState   = std::nullopt,
            .originSource =
                xanadu::PouchOrigin::Source{st.documentId().str(),
                                            openView.version, selStart, selEnd,
                                            std::nullopt, openView.selection},
            .sourceStoreIndex = openView.storeIndex,
        },
        screenX, screenY);
    return true;
  };

  state->mouseDownHandler =
      [&kineticTetherEngine, &session, renderer, state, zigzagPresentation,
       &zigzagStoreIndex](const int mx, const int my,
                          const std::uint8_t button) -> bool {
    if (button != 1 || 0 == (SDL_GetModState() & SDL_KMOD_ALT)) {
      return false;
    }
    const auto generation = kineticTetherEngine.generation();
    renderer->pickThen(
        mx, my,
        [&kineticTetherEngine, &session, mx, my, state, zigzagPresentation,
         &zigzagStoreIndex,
         generation](RenderState &, const render::PickingResult &pick) {
          if (kineticTetherEngine.generation() != generation) return;
          const auto screenX = static_cast<float>(mx);
          const auto screenY =
              static_cast<float>(state->view.screenHeight - my);
          if (!pick.semanticTarget || !pick.semanticTarget->cellRef) {
            return;
          }
          const auto cellRef =
              static_cast<zigzag::CellRef>(*pick.semanticTarget->cellRef);
          if (zigzag::isEphemeral(cellRef)) {
            return;
          }
          const auto &manifold = zigzagPresentation->manifold();
          const auto spans     = manifold.contentOf(cellRef);
          if (spans.empty()) {
            return;
          }
          const auto &bridgeStore = session->store(zigzagStoreIndex);
          const auto &target      = *pick.semanticTarget;
          if (target.documentId != bridgeStore.documentId().str() ||
              target.microversion != zigzagPresentation->sliceHead().str())
            return;
          kineticTetherEngine.startDrag(
              xanadu::TetherPayload{
                  .spans           = {spans.begin(), spans.end()},
                  .previewText     = manifold.textOf(cellRef, bridgeStore),
                  .originVersion   = zigzagPresentation->sliceHead(),
                  .originDocIndex  = 0,
                  .originCharStart = 0,
                  .originCharEnd   = static_cast<std::uint32_t>(
                      manifold.textOf(cellRef, bridgeStore).size()),
                  .originScreenPos = glm::vec2(screenX, screenY),
                  .originKind      = xanadu::PouchOriginKind::ZigzagCell,
                  .originCell      = cellRef,
                  .originSliceIndex =
                      static_cast<std::uint32_t>(zigzagStoreIndex),
                  .originRankCoord = "d.1: #" + std::to_string(cellRef),
                  .originOpRef     = std::nullopt,
                  .originDocState  = std::nullopt,
                  .originSource =
                      xanadu::PouchOrigin::Source{
                          bridgeStore.documentId().str(),
                          zigzagPresentation->sliceHead(), 0,
                          static_cast<std::uint32_t>(
                              manifold.textOf(cellRef, bridgeStore).size()),
                          cellRef},
                  .sourceStoreIndex = zigzagStoreIndex,
              },
              screenX, screenY);
        });
    return true;
  };

  state->mouseMotionHandler = [&pouchDrawer, &kineticTetherEngine,
                               state](const int mx, const int my,
                                      const std::uint32_t /*buttons*/) -> bool {
    const auto screenX = static_cast<float>(mx);
    const auto screenY = static_cast<float>(state->view.screenHeight - my);

    if (kineticTetherEngine.isDragging()) {
      kineticTetherEngine.updateDrag(screenX, screenY);
      kineticTetherEngine.setCollecting(
          pouchDrawer.isOpen() &&
          (pouchDrawer.zoneAt(screenX, screenY).has_value() ||
           pouchDrawer.forge().containsLeft(screenX, screenY) ||
           pouchDrawer.forge().containsRight(screenX, screenY)));
      return true;
    }
    pouchDrawer.forge().setDragGuide(0.0F, 0.0F, 0.0F, 0.0F, false);
    return false;
  };

  state->mouseUpHandler = [&pouchDrawer, &kineticTetherEngine, &session, &views,
                           renderer, state](const int mx, const int my,
                                            const std::uint8_t button) -> bool {
    if (button != 1) { // 1 = SDL_BUTTON_LEFT
      return false;
    }
    const auto screenX = static_cast<float>(mx);
    const auto screenY = static_cast<float>(state->view.screenHeight - my);
    pouchDrawer.forge().setDragGuide(0.0F, 0.0F, 0.0F, 0.0F, false);

    // 1. If kinetic tether is currently dragging:
    if (kineticTetherEngine.isDragging()) {
      if (pouchDrawer.isOpen()) {
        const bool hitZone = pouchDrawer.zoneAt(screenX, screenY).has_value();
        const bool hitLeft = pouchDrawer.forge().containsLeft(screenX, screenY);
        const bool hitRight =
            pouchDrawer.forge().containsRight(screenX, screenY);
        if (hitZone || hitLeft || hitRight) {
          const auto &payload = kineticTetherEngine.payload();
          if (!pouchDrawer.handleQuotationDrop(payload, screenX, screenY))
            state->showDialog(
                render::DiagnosticSeverity::Warning,
                "Quotation source unavailable",
                "The selected quotation could not be placed in the pouch.");
          kineticTetherEngine.cancelDrag();
          return true;
        }
        if (pouchDrawer.contains(screenX, screenY)) {
          kineticTetherEngine.cancelDrag();
          state->showDialog(render::DiagnosticSeverity::Warning,
                            "Choose a quotation destination",
                            "Drop into a pouch zone or onto a bench.");
          return true;
        }
      }
      const auto payload    = kineticTetherEngine.payload();
      const auto generation = kineticTetherEngine.generation();
      renderer->runWithState([&kineticTetherEngine, &views, &session, renderer,
                              state, payload, generation, mx, my, screenX,
                              screenY](RenderState &before) {
        struct Destination {
          std::shared_ptr<Doc> doc;
          std::size_t store;
          xanadu::MicroversionId version;
          xanadu::XanadocSelection selection;
          std::uint64_t edits;
        };
        std::vector<Destination> destinations;
        for (std::size_t i = 0;
             i < before.docs.size() && i < session->views().size(); ++i) {
          const auto &view = session->views()[i];
          destinations.push_back({before.docs[i], view.storeIndex, view.version,
                                  view.selection,
                                  before.docs[i]->editGeneration()});
        }
        renderer->pickThen(
            mx, my,
            [&kineticTetherEngine, &views, &session, state, payload, generation,
             destinations = std::move(destinations), screenX,
             screenY](RenderState &rState, const render::PickingResult &pick) {
              if (!kineticTetherEngine.isDragging() ||
                  kineticTetherEngine.generation() != generation)
                return;
              if ((render::tagKindGlyph == pick.tag.kind ||
                   render::tagKindPage == pick.tag.kind) &&
                  pick.tag.docIndex < rState.docs.size()) {
                const auto doc = pick.tag.docIndex;
                if (doc >= destinations.size() ||
                    doc >= session->views().size() ||
                    rState.docs[doc] != destinations[doc].doc ||
                    session->storeIndexOf(doc) != destinations[doc].store ||
                    session->versionOf(doc) != destinations[doc].version ||
                    session->views()[doc].selection !=
                        destinations[doc].selection ||
                    rState.docs[doc]->editGeneration() !=
                        destinations[doc].edits) {
                  kineticTetherEngine.cancelDrag();
                  state->showDialog(
                      render::DiagnosticSeverity::Warning,
                      "Quotation destination changed",
                      "Choose where to place the quotation again.");
                  return;
                }
                if (const auto at = rState.docs[doc]->offsetForPick(pick.tag)) {
                  const bool ontoItself =
                      xanadu::PouchOriginKind::Document == payload.originKind &&
                      payload.originSource &&
                      session->store(session->storeIndexOf(doc))
                              .documentId()
                              .str() == payload.originSource->authority &&
                      session->versionOf(doc) ==
                          payload.originSource->version &&
                      session->views()[doc].selection ==
                          payload.originSource->selection &&
                      *at >= payload.originCharStart &&
                      *at <= payload.originCharEnd;
                  kineticTetherEngine.cancelDrag();
                  if (!ontoItself) {
                    if (payload.originSource) {
                      if (const auto source = payload.sourceStoreIndex) {
                        views.transcludeSpansAt(rState, doc, *at,
                                                session->store(*source),
                                                payload.spans);
                      } else {
                        state->showDialog(
                            render::DiagnosticSeverity::Warning,
                            "Quotation source unavailable",
                            "The source store is no longer open.");
                      }
                    }
                  }
                  return;
                }
              }
              kineticTetherEngine.endDrag(screenX, screenY);
            });
      });
      return true;
    }

    kineticTetherEngine.cancelDrag();
    return false;
  };
  pouchDrawer.setDragHandler([&kineticTetherEngine,
                              state](const gleditor::ui::PointerEvent &event) {
    if (!kineticTetherEngine.isDragging()) return false;
    if (event.phase == gleditor::ui::PointerPhase::Move)
      return state->mouseMotionHandler(static_cast<int>(event.x),
                                       static_cast<int>(event.y), 0);
    if (event.phase == gleditor::ui::PointerPhase::Release && event.button == 1)
      return state->mouseUpHandler(static_cast<int>(event.x),
                                   static_cast<int>(event.y), event.button);
    if (event.phase == gleditor::ui::PointerPhase::Cancel) {
      kineticTetherEngine.cancelDrag();
      return true;
    }
    return false;
  });

  // The reader asked for a store that is a slice and nothing else: put the
  // keyboard and the camera on it, as Alt+Home would.
  const auto enterSlice = [&views, &state, &keyboardPane, zigzagPresentation] {
    keyboardPane.enterZigzag();
    views.placeCameraWhenReady(
        [&views, &state, zigzagPresentation, placedFrames = 0]() mutable {
          if (!views.presentationTransform() || ++placedFrames < 2) {
            return false;
          }
          if (const auto centre = zigzagPresentation->focusCentre()) {
            std::scoped_lock locker(state->view);
            state->view.pos.x = centre->x;
            state->view.pos.y = centre->y;
          }
          return true;
        });
  };
  const auto showSliceOf = [&session, &views, &bindZigzag, &renderer,
                            &viewCoordinator,
                            enterSlice](const std::size_t storeIndex) {
    viewCoordinator.openSliceOnly();
    renderer->runWithState([&session, &views, &bindZigzag, enterSlice,
                            storeIndex](RenderState &rState) {
      const auto &opened = session->store(storeIndex);
      if (!opened.homeCell()) return;
      const auto &open = session->views();
      for (std::size_t i = 0; i < open.size() && i < rState.docs.size(); ++i) {
        if (open[i].storeIndex == storeIndex) {
          views.activateDocument(rState, static_cast<std::uint32_t>(i));
          break;
        }
      }
      bindZigzag(rState, storeIndex, opened.primaryCurrentVersion());
      enterSlice();
    });
  };
  views.systemSliceOpened = showSliceOf;

  std::optional<xanadu::ReadingPlace> resuming;
  if (!opts.hasExplicitStore && opts.askedVersion.empty() &&
      opts.read.empty() && opts.alongside.empty() && extraImports.empty() &&
      opts.background.empty()) {
    resuming = session->lastPlace();
  }
  std::vector<std::optional<std::uint32_t>> resumedAt;
  std::vector<std::uint32_t> resumedLengths;
  std::optional<std::size_t> resumedSystemStore;
  if (resuming) {
    namespace fs       = std::filesystem;
    std::uint32_t next = 0;
    for (const auto &document : resuming->documents) {
      std::optional<std::size_t> storeIndex;
      std::optional<xanadu::SystemDocKind> systemKind;
      for (std::uint8_t k = 0;
           k < static_cast<std::uint8_t>(xanadu::SystemDocKind::Count); ++k) {
        const auto kind = static_cast<xanadu::SystemDocKind>(k);
        if (document.storePath == xanadu::systemDocDirectory(kind).string()) {
          systemKind = kind;
        }
      }
      try {
        if (systemKind) {
          // A system store is read through the session's own loader, which
          // brings it up to date; what the tab held was its page, and the
          // store has the slice to show instead.
          storeIndex = session->systemStoreIndex(*systemKind);
        } else if (document.storePath == session->path(0)) {
          storeIndex = 0;
        } else if (fs::exists(fs::path(document.storePath) / "ops.nodes")) {
          storeIndex = session->loadAuxiliaryStore(document.storePath);
        }
      } catch (const std::exception &err) {
        std::cerr << "xuzz: cannot reopen " << document.storePath << ": "
                  << err.what() << "\n";
      }
      if (!storeIndex) {
        resumedAt.emplace_back();
        resumedLengths.push_back(0);
        continue;
      }
      const auto &store = session->store(*storeIndex);
      auto version      = xanadu::MicroversionId::parse(document.version);
      if (systemKind || (!version.isZero() && !store.getOp(version))) {
        version = store.primaryCurrentVersion();
      }
      if (systemKind) resumedSystemStore = *storeIndex;
      views.showAlongside(version, 0.0F, *storeIndex);
      resumedAt.emplace_back(next++);
      resumedLengths.push_back(
          static_cast<std::uint32_t>(store.textOf(version).size()));
    }
    if (0 == next) {
      resuming.reset();
    }
  }
  if (resuming) {
    views.restorePlace(*resuming, resumedAt, resumedLengths);
    if (!resuming->zigzagStore.empty()) {
      renderer->runWithState([&session, &bindZigzag, &zigzagPresentation,
                              &keyboardPane,
                              place = *resuming](RenderState &rState) {
        for (std::size_t i = 0; i < session->storeCount(); ++i) {
          if (session->path(i) != place.zigzagStore) {
            continue;
          }
          const auto version =
              xanadu::MicroversionId::parse(place.zigzagVersion);
          bindZigzag(rState, i,
                     version.isZero()
                         ? session->store(i).primaryCurrentVersion()
                         : version);
          if (place.zigzagFocus) {
            zigzagPresentation->focusCell(*place.zigzagFocus);
          }
          if (place.zigzagHasKeyboard) {
            keyboardPane.enterZigzag();
          }
          break;
        }
      });
    }
    if (resumedSystemStore &&
        session->path(*resumedSystemStore) != resuming->zigzagStore) {
      showSliceOf(*resumedSystemStore);
    }
    renderer->runWithState(
        [&linkContext, saved = resuming->link](RenderState &) {
          if (saved)
            linkContext.restoreSelection(*saved);
          else
            linkContext.restoreCurrentSelection();
        });
  } else if (opts.askedVersion.empty() && opts.read.empty() &&
             opts.alongside.empty() && extraImports.empty()) {
    const auto &primaryStore = session->store(0);
    views.showAlongside(primaryStore.primaryCurrentVersion(), 0.0F, 0);
    // A store that is all slice -- a query's result, say -- has an empty
    // page to show and its cells pinned at the page's edge, the rows off
    // the window. Open on what it holds: the slice, as Alt+Home would.
    if (primaryStore.homeCell() &&
        primaryStore.rebuild(primaryStore.primaryCurrentVersion()).length() ==
            0) {
      // Queued, as a resumed session's is: the pane's change handler, which
      // tells the presentation it has the keyboard, is set below.
      renderer->runWithState([enterSlice](RenderState &) { enterSlice(); });
    }
  } else {
    views.showAlongside(opening, 0.0F, openingStore);
  }

  std::optional<std::size_t> openedSystemStore;
  for (const auto &[extraVer, sIdx] : extraImports) {
    views.showAlongside(extraVer, 0.0F, sIdx);
    if (session->store(sIdx).isSystem()) openedSystemStore = sIdx;
  }
  if (openedSystemStore) showSliceOf(*openedSystemStore);
  if (!opts.alongside.empty()) {
    views.showAlongside(xanadu::MicroversionId::parse(opts.alongside), 0.0F, 0);
  }
  for (const auto &[storeIndex, also] : readPublications) {
    if (also != opening || storeIndex != openingStore) {
      views.showAlongside(also, 0.0F, storeIndex);
    }
  }
  for (const auto &behind : opts.background) {
    views.showAlongside(behind, kBackgroundDepthZ, 0);
  }
  if (opts.onionSkin) {
    views.setOnionSkin(true);
  }
  // The first tab is lit unless a system store was opened: its tab is, with
  // its slice, and lighting the first would show one tab over another's cells.
  if (!resuming && !openedSystemStore) {
    views.selectDoc(0);
  }

  // Audio & Video Widgets
  std::vector<std::shared_ptr<gleditor::MediaWidget>> audioWidgets;
  const auto loadOrWarn = [](auto &widget, auto &&makeResource,
                             const std::string_view mrl) {
    try {
      const auto resource = makeResource();
      if (const auto loaded = widget.load(resource); !loaded) {
        GLEDITOR_LOG_WARN("xuzz.media", "cannot load {}: {}", mrl,
                          gleditor::toString(loaded.error()));
      }
    } catch (const std::exception &error) {
      GLEDITOR_LOG_WARN("xuzz.media", "cannot load {}: {}", mrl, error.what());
    }
  };
  for (const auto &mrl : opts.audioMrls) {
    auto w = std::make_shared<gleditor::MediaWidget>();
    if (mrl == "white-noise" || mrl == "test") {
      std::vector<std::byte> dummy(1024, std::byte{0x55});
      auto stream =
          std::make_shared<gleditor::MemoryMediaStream>(std::move(dummy));
      loadOrWarn(
          *w,
          [&] {
            return gleditor::MediaResource::fromStream(stream,
                                                       "White Noise (48 kHz)");
          },
          mrl);
    } else {
      loadOrWarn(
          *w, [&] { return gleditor::MediaResource::fromFile(mrl); }, mrl);
    }
    w->setTitle(fs::path(mrl).filename().string());
    w->setVisible(true);
    renderer->addFrameContributor(w.get());
    renderer->addPickObserver(w.get());
    state->accessibility->addSource(w.get());
    audioWidgets.push_back(w);
  }

  std::vector<std::shared_ptr<gleditor::MediaWidget>> videoWidgets;
  for (const auto &mrl : opts.videoMrls) {
    auto w = std::make_shared<gleditor::MediaWidget>();
    if (mrl == "test" || mrl == "pattern") {
      std::vector<std::byte> dummy(2048, std::byte{0xAA});
      auto stream =
          std::make_shared<gleditor::MemoryMediaStream>(std::move(dummy));
      loadOrWarn(
          *w,
          [&] {
            return gleditor::MediaResource::fromStream(stream,
                                                       "Sample Video (1080p)");
          },
          mrl);
    } else {
      loadOrWarn(
          *w, [&] { return gleditor::MediaResource::fromFile(mrl); }, mrl);
    }
    w->setTitle(fs::path(mrl).filename().string());
    w->setVisible(true);
    renderer->addFrameContributor(w.get());
    renderer->addPickObserver(w.get());
    state->accessibility->addSource(w.get());
    videoWidgets.push_back(w);
  }

  renderer->runWithState([&audioWidgets, &videoWidgets](RenderState &rState) {
    if (!rState.docs.empty()) {
      for (std::size_t i = 0; i < audioWidgets.size(); ++i) {
        const auto dIdx = std::min(i, rState.docs.size() - 1);
        if (rState.docs[dIdx]) {
          audioWidgets[i]->attachToPage(rState.docs[dIdx], 0, 30.0F,
                                        110.0F +
                                            static_cast<float>(i) * 140.0F);
          audioWidgets[i]->setSize(340.0F, 120.0F);
        }
      }
      for (std::size_t i = 0; i < videoWidgets.size(); ++i) {
        videoWidgets[i]->setScreenPosition(
            30.0F, 80.0F + static_cast<float>(i) * 200.0F);
        videoWidgets[i]->setSize(340.0F, 180.0F);
      }
    }
  });

  // 7. Application & Command Registration
  gleditor::Application app(state, renderer, opts.backend, "Xuzz");
  radialMenu->setActionHandler(
      [&app, &session, &views, &quotationOverlay](
          const std::string &id, const std::string &action,
          const std::uint32_t docIndex, const std::uint32_t charOffset,
          const std::uint32_t charLength) {
        if (action.starts_with("run:")) {
          std::ignore = app.commands().run(std::string_view(action).substr(4));
        } else if (id == "format:bold") {
          session->markDecorated(
              docIndex, charOffset, charLength,
              gleditor::decorationBit(gleditor::Decoration::Bold));
        } else if (id == "format:italic") {
          session->markDecorated(
              docIndex, charOffset, charLength,
              gleditor::decorationBit(gleditor::Decoration::Italic));
        } else if (id == "format:underline") {
          session->markDecorated(
              docIndex, charOffset, charLength,
              gleditor::decorationBit(gleditor::Decoration::Underline));
        } else if (id == "format:superscript") {
          session->markDecorated(
              docIndex, charOffset, charLength,
              gleditor::decorationBit(gleditor::Decoration::Superscript));
        } else if (id == "format:subscript") {
          session->markDecorated(
              docIndex, charOffset, charLength,
              gleditor::decorationBit(gleditor::Decoration::Subscript));
        } else if (id == "align:left") {
          session->setAlignment(docIndex, charOffset, charLength,
                                gleditor::TextAlign::Left);
        } else if (id == "align:centre" || id == "align:center") {
          session->setAlignment(docIndex, charOffset, charLength,
                                gleditor::TextAlign::Centre);
        } else if (id == "align:right") {
          session->setAlignment(docIndex, charOffset, charLength,
                                gleditor::TextAlign::Right);
        } else if (id == "align:justify") {
          session->setAlignment(docIndex, charOffset, charLength,
                                gleditor::TextAlign::Justify);
        } else if (id == "op:pagebreak") {
          session->insertBreak(docIndex, charOffset);
        } else if (id == "op:transclude") {
          views.transcludeSelection();
        } else if (id == "op:quote") {
          quotationOverlay.toggle();
        } else if (id == "info:author") {
          std::string authorStr = "Local Sovereign Author";
          if (const auto *ps = session->userPermascroll()) {
            authorStr = std::format("Author OpenPGP: {}",
                                    ps->config().masterIdentity.view());
          }
          std::cout << "xuzz: " << authorStr << "\n";
        }
      });

  // A. Xanadoc Commands
  app.commands().registerAction(std::string(xanadu::settings::kKeymapQuit),
                                "save and close", [state, &session] {
                                  session->saveAll();
                                  state->alive = false;
                                });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapSave),
                                "save or preserve active document",
                                [&views] { views.saveCurrent(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapClose),
                                "close the active document",
                                [&views] { views.closeActive(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapNextDoc),
                                "switch to next document",
                                [&views] { views.nextDoc(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapPrevDoc),
                                "switch to previous document",
                                [&views] { views.prevDoc(); });

  for (int i = 1; i <= 9; ++i) {
    const auto targetIndex = static_cast<std::uint32_t>(i - 1);
    app.commands().registerAction(
        "doc-" + std::to_string(i), "switch to document " + std::to_string(i),
        [&views, targetIndex] { views.selectDoc(targetIndex); });
  }

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapHypertimeMap),
      "show or hide the hypertime map", [&map] { map.toggle(); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapRadialMenu),
      "open radial menu for formatting and alignment",
      [state, radialMenu, renderer] {
        renderer->runWithState(
            [state, radialMenu, renderer](RenderState &rState) {
              if (radialMenu->isOpen()) {
                radialMenu->close();
                return;
              }
              auto *const caret   = renderer->editCaret();
              std::uint32_t doc   = 0;
              std::uint32_t start = 0;
              std::uint32_t len   = 0;
              if (caret && caret->active() &&
                  caret->documentIndex() < rState.docs.size()) {
                doc = caret->documentIndex();
                if (caret->hasSelection()) {
                  start = caret->selectionStart();
                  len   = caret->selectionEnd() - start;
                } else {
                  start = caret->byteOffset();
                }
              }
              auto mx = static_cast<float>(state->mouseX);
              auto my = static_cast<float>(state->mouseY);
              if (mx <= 0.0F && my <= 0.0F) {
                if (const auto click = state->lastClickPosition()) {
                  mx = static_cast<float>(click->x);
                  my = static_cast<float>(click->y);
                }
              }
              radialMenu->openAtWindowCoords(mx, my, doc, start, len);
            });
      });

  app.commands().registerAction(std::string(xanadu::settings::kKeymapBack),
                                "go to the previous state, losing nothing",
                                [&views] { views.back(); });

  // The lens verbs stay registered even without --lens: a picker pick
  // creates the surface lazily, and its RouterLens needs open/back.
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLensNextPage),
      "materialize the lens's next deferred page", [&lensSurface] {
        if (lensSurface != nullptr && lensSurface->materializeNextStub()) {
          GLEDITOR_LOG_INFO("xuzz.lens", "materialized next page");
        }
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLensCommit),
      "commit the lens's dirty edits to its source", [&lensSurface] {
        if (lensSurface != nullptr && lensSurface->commitDirty()) {
          GLEDITOR_LOG_INFO("xuzz.lens", "committed dirty edits");
        }
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLensPromote),
      "promote the focused row or page into the annotation store",
      [&lensSurface] {
        if (lensSurface != nullptr && lensSurface->promoteFocused()) {
          GLEDITOR_LOG_INFO("xuzz.lens", "promoted the focused cell");
        }
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLensOpen),
      "mount the focused file cell's delegate lens (RouterLens)",
      [&lensSurface] {
        if (lensSurface != nullptr && lensSurface->openFocusedDelegate()) {
          GLEDITOR_LOG_INFO("xuzz.lens",
                            "mounted the focused cell's delegate lens");
        }
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLensBack),
      "unmount the delegate lens at or above the focus", [&lensSurface] {
        if (lensSurface != nullptr && lensSurface->backOutOfMount()) {
          GLEDITOR_LOG_INFO("xuzz.lens", "unmounted the delegate lens");
        }
      });

  // Browse-to-open: the picker projects a directory tree into the same
  // slice view the lens surface adopts into, so finding a source and
  // opening it are two halves of one gesture. Registered without
  // --lens too -- the pick creates the LensSurfaceContributor lazily.
  const auto openLensSource = [&] {
    if (lensPicker != nullptr && !lensPicker->finished()) {
      return; // already up
    }
    const fs::path root = lensPickerDir.value_or(fs::current_path());
    auto picker         = std::make_unique<xanadu::ui::LensFilePicker>(root);
    auto *const raw     = picker.get();
    raw->setLabel("lens source: " + root.string());
    // The sink hops to the render thread: adoptDocument rewrites the
    // visualizer's store/engine, which the render loop reads every frame.
    raw->setDocumentSink(
        [renderer, zigzagPresentation](zigzag::ZzStructureDocument &&doc) {
          const auto sourcePath = doc.meta.name;
          renderer->runWithState([zigzagPresentation, doc = std::move(doc),
                                  sourcePath](RenderState &) mutable {
            zigzagPresentation->adoptDocument(std::move(doc), sourcePath);
          });
        });
    // Hand the slice view back to what was showing before the picker:
    // the live lens's projection, or the bound xanadu store. Every finish
    // path -- pick, failed pick, cancel -- runs this.
    const auto restoreSliceView = [&] {
      if (lensSurface != nullptr) {
        lensSurface->resumeView();
      } else {
        renderer->runWithState([&bindZigzag, &session, &zigzagStoreIndex,
                                &sliceHeads](RenderState &rState) {
          const auto it = sliceHeads.find(zigzagStoreIndex);
          bindZigzag(
              rState, zigzagStoreIndex,
              it != sliceHeads.end()
                  ? it->second
                  : session->store(zigzagStoreIndex).primaryCurrentVersion());
        });
      }
    };
    // root is a local: the handler outlives this frame, so it takes a copy.
    raw->setOnPick([&, root, restoreSliceView](const fs::path &path) {
      // The picker is already finished and deactivated here; its scope
      // registration comes down first so no exit below can skip it.
      lensPickerScope.reset();
      lensPickerDir = path.has_parent_path() ? path.parent_path() : root;
      auto lens     = zigzag::openLensUri(path.string());
      if (!lens) {
        GLEDITOR_LOG_WARN("xuzz.lens", "cannot open {} as a lens: {}",
                          path.string(), lens.error());
        restoreSliceView();
        return;
      }
      const auto label = path.string();
      try {
        if (lensSurface != nullptr) {
          lensSurface->swapLens(std::move(*lens), label);
        } else {
          lensSurface = std::make_unique<LensSurfaceContributor>(
              std::move(*lens), *zigzagPresentation, label, session->store(0));
          auto *const surface = lensSurface.get();
          renderer->runWithState([renderer, surface](RenderState &) {
            renderer->addFrameContributor(surface);
          });
        }
        GLEDITOR_LOG_INFO("xuzz.lens", "opened {} as a lens", label);
      } catch (const std::exception &err) {
        GLEDITOR_LOG_WARN("xuzz.lens", "cannot project {}: {}", label,
                          err.what());
        restoreSliceView(); // the old surface outlives a failed swap
      }
    });
    raw->setOnCancel([&] {
      lensPickerScope.reset();
      restoreSliceView();
    });
    if (lensSurface != nullptr) {
      lensSurface->suspendView();
    }
    // A finished picker being replaced may still hold a live registration
    // (a finish path that skipped its handler); it comes down while the
    // scope it names is still alive, not after the unique_ptr swap below
    // destroys it.
    lensPickerScope.reset();
    lensPicker      = std::move(picker);
    lensPickerScope = state->focusManager.registerScope(
        *raw, {.allowedCommands = {"quit", "std:xuzz/quit"}});
    raw->open();
  };
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLensOpenSource),
      "browse for a local file or directory and open it as a lens",
      openLensSource);

  app.commands().registerAction(std::string(xanadu::settings::kKeymapNewDoc),
                                "create a new sovereign document quad",
                                [&views] { views.newDocument(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapForward),
                                "go to the next state in hypertime",
                                [&views] { views.forward(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapOpenDoc),
                                "open a document or system xanadoc",
                                [&views] { views.openDocumentPalette(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapOnionSkin),
                                "toggle 3D multi-document onion skinning mode",
                                [&views] { views.toggleOnionSkin(); });

  const auto togglePouchAction = [&pouchDrawer] { pouchDrawer.toggle(); };
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchToggle),
      "toggle screen-edge pouch drawer and clasp bench", togglePouchAction);
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchToggleF2),
      "toggle screen-edge pouch drawer and clasp bench", togglePouchAction);

  const auto toggleTelescopeAction = [&swarmTelescope] {
    swarmTelescope.toggle();
  };
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPublicationDiscovery),
      "discover signed publications by topic or author key",
      [&views, &swarmTelescope] {
        swarmTelescope.setVisible(false);
        views.discoverPublications();
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLinkPackagePublish),
      "publish independent links", [&views, &swarmTelescope] {
        swarmTelescope.setVisible(false);
        views.publishIndependentLinks();
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLinksResponses),
      "discover links and responses", [&views, &swarmTelescope] {
        swarmTelescope.setVisible(false);
        views.linksAndResponses();
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPublicationUpdates),
      "review verified publication updates", [&views, &swarmTelescope] {
        swarmTelescope.setVisible(false);
        views.publicationUpdates();
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapTelescopeToggle),
      "toggle decentralized swarm telescope overlay", toggleTelescopeAction);
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapTelescopeToggleF3),
      "toggle decentralized swarm telescope overlay", toggleTelescopeAction);

  const auto toggleQuotationAction = [&quotationOverlay] {
    quotationOverlay.toggle();
  };
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapQuotationToggle),
      "toggle quoted structure builder overlay", toggleQuotationAction);
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapQuotationToggleF9),
      "toggle quoted structure builder overlay (F9)", toggleQuotationAction);

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapTensionPhysicsToggle),
      "toggle 3-way tension spring layout simulation",
      [&links] { links.togglePhysics(); });

  const auto unlockTranscopyrightAction = [&views] {
    views.unlockTranscopyrightAtCaret();
  };
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapUnlockTranscopyrightF5),
      "unlock transcopyright span at caret or selection",
      unlockTranscopyrightAction);
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapUnlockTranscopyrightCtrlU),
      "unlock transcopyright span at caret or selection",
      unlockTranscopyrightAction);

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapScrubForward),
      "scrub forward in hypertime history",
      [&views] { views.scrubHistory(false); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapScrubBackward),
      "scrub backward in hypertime history",
      [&views] { views.scrubHistory(true); });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapTransclude),
      "transclude the selection into a second document",
      [&views] { views.transcludeSelection(); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapXanalink),
      "mark one end of a xanalink, then join it to another "
      "selection -- in this document or any other open one",
      [&views] { views.linkSelection(); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapCancelQuotation),
      "cancel a quotation pickup or pending drop",
      [&kineticTetherEngine] { kineticTetherEngine.cancelDrag(); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapCancelLink),
      "forget a xanalink that was begun and not finished",
      [&views, &kineticTetherEngine] {
        kineticTetherEngine.cancelDrag();
        views.cancelLink();
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapBeams),
      "show or hide the links and transclusions between documents",
      [&links] { links.toggle(); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapConvergenceToggle),
      "show or hide the branch convergence assistant banner",
      [&convergenceOverlay] {
        if (convergenceOverlay.isConvergenceActive()) {
          convergenceOverlay.setConvergenceActive(false);
          convergenceOverlay.setPaletteVisible(false);
        } else if (convergenceOverlay.isBannerVisible()) {
          convergenceOverlay.setBannerVisible(false);
        } else {
          convergenceOverlay.setBannerVisible(true);
        }
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapConvergenceAdoptSpan),
      "adopt active span in branch convergence assistant",
      [&convergenceOverlay] {
        static_cast<void>(convergenceOverlay.adoptSelectedSpan());
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapConvergenceRetainEditions),
      "retain both branches as separate editions", [&convergenceOverlay] {
        static_cast<void>(
            convergenceOverlay.retainBothAsNamedEditions("main", "peer"));
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapConvergenceSynthesizeEdition),
      "synthesize unified edition from converged branches",
      [&convergenceOverlay] {
        static_cast<void>(convergenceOverlay.synthesizeNewEdition());
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapSworph),
      "let a link coming into view bring its far document over",
      [&links] { links.setSworph(!links.sworphing()); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPublish),
      "publish the document the caret is in, so it can be read "
      "off this machine",
      [&views, &opts] {
        views.publishCurrent(opts.publishAs.empty() ? std::string{"document"}
                                                    : opts.publishAs);
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPublicationStatus),
      "review publication status and retry",
      [&views] { views.publicationStatus(); });
  app.commands().registerAction("publication-status",
                                "review publication status and retry",
                                [&views] { views.publicationStatus(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapHistory),
                                "print every state to the terminal",
                                [&views] { views.printHistory(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapDelete),
                                "stop pointing at the selection",
                                [&views] { views.deleteSelection(); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapDeleteForward),
      "delete the selection or the character after the caret",
      [&views] { views.deleteForward(); });
  app.commands().registerAction(std::string(xanadu::settings::kKeymapNewline),
                                "start a new line at the caret", [state] {
                                  const std::scoped_lock locker(
                                      state->typedMutex);
                                  state->typedText += '\n';
                                });
  {
    using gleditor::CaretMotion;
    namespace keys = xanadu::settings;
    const std::tuple<std::string_view, std::string_view, CaretMotion,
                     const char *>
        motions[] = {
            {keys::kKeymapCaretLeft, keys::kKeymapSelectLeft, CaretMotion::Left,
             "a character left"},
            {keys::kKeymapCaretRight, keys::kKeymapSelectRight,
             CaretMotion::Right, "a character right"},
            {keys::kKeymapCaretUp, keys::kKeymapSelectUp, CaretMotion::Up,
             "up a line"},
            {keys::kKeymapCaretDown, keys::kKeymapSelectDown, CaretMotion::Down,
             "down a line"},
            {keys::kKeymapCaretWordLeft, keys::kKeymapSelectWordLeft,
             CaretMotion::WordLeft, "to the previous word"},
            {keys::kKeymapCaretWordRight, keys::kKeymapSelectWordRight,
             CaretMotion::WordRight, "to the next word"},
            {keys::kKeymapCaretLineStart, keys::kKeymapSelectLineStart,
             CaretMotion::LineStart, "to the start of the line"},
            {keys::kKeymapCaretLineEnd, keys::kKeymapSelectLineEnd,
             CaretMotion::LineEnd, "to the end of the line"},
            {keys::kKeymapCaretDocStart,
             {},
             CaretMotion::DocumentStart,
             "to the start of the document"},
            {keys::kKeymapCaretDocEnd,
             {},
             CaretMotion::DocumentEnd,
             "to the end of the document"},
        };
    for (const auto &[move, select, motion, where] : motions) {
      app.commands().registerAction(
          std::string(move), std::string("move the caret ") + where,
          [&views, motion] { views.moveCaret(motion, false); });
      if (!select.empty()) {
        app.commands().registerAction(
            std::string(select), std::string("extend the selection ") + where,
            [&views, motion] { views.moveCaret(motion, true); });
      }
    }
  }
  app.commands().registerAction(std::string(xanadu::settings::kKeymapPageBreak),
                                "insert a page break at the caret position",
                                [&views] { views.insertPageBreakAtCaret(); });

  const auto applyDecoration = [&session,
                                renderer](const gleditor::Decoration deco) {
    renderer->runWithState([&session, renderer, deco](RenderState &rState) {
      auto *const caret = renderer->editCaret();
      if (caret && caret->active() &&
          caret->documentIndex() < rState.docs.size() &&
          caret->hasSelection()) {
        const auto doc   = caret->documentIndex();
        const auto start = caret->selectionStart();
        const auto len   = caret->selectionEnd() - start;
        session->markDecorated(doc, start, len, gleditor::decorationBit(deco));
      }
    });
  };

  app.commands().registerAction(
      "format-bold", "toggle bold on selected text",
      [applyDecoration] { applyDecoration(gleditor::Decoration::Bold); });
  app.commands().registerAction(
      "format-italic", "toggle italic on selected text",
      [applyDecoration] { applyDecoration(gleditor::Decoration::Italic); });
  app.commands().registerAction(
      "format-underline", "toggle underline on selected text",
      [applyDecoration] { applyDecoration(gleditor::Decoration::Underline); });
  app.commands().registerAction(
      "format-strikethrough", "toggle strikethrough on selected text",
      [applyDecoration] {
        applyDecoration(gleditor::Decoration::Strikethrough);
      });
  app.commands().registerAction(
      "format-superscript", "toggle superscript on selected text",
      [applyDecoration] {
        applyDecoration(gleditor::Decoration::Superscript);
      });
  app.commands().registerAction(
      "format-subscript", "toggle subscript on selected text",
      [applyDecoration] { applyDecoration(gleditor::Decoration::Subscript); });

  // Hyphenated & Legacy Script Action Aliases
  app.commands().registerAction("save", "save or preserve active document",
                                [&views] { views.saveCurrent(); });
  app.commands().registerAction("save-document",
                                "save or preserve active document",
                                [&views] { views.saveCurrent(); });
  app.commands().registerAction("close", "close active document",
                                [&views] { views.closeActive(); });
  app.commands().registerAction("close-doc", "close active document",
                                [&views] { views.closeActive(); });
  app.commands().registerAction("next-doc", "switch to next document",
                                [&views] { views.nextDoc(); });
  app.commands().registerAction("prev-doc", "switch to previous document",
                                [&views] { views.prevDoc(); });
  app.commands().registerAction("map", "show or hide the hypertime map",
                                [&map] { map.toggle(); });
  app.commands().registerAction(
      "radial-menu", "open radial menu for formatting and alignment",
      [state, radialMenu, renderer] {
        renderer->runWithState(
            [state, radialMenu, renderer](RenderState &rState) {
              if (radialMenu->isOpen()) {
                radialMenu->close();
                return;
              }
              auto *const caret   = renderer->editCaret();
              std::uint32_t doc   = 0;
              std::uint32_t start = 0;
              std::uint32_t len   = 0;
              if (caret && caret->active() &&
                  caret->documentIndex() < rState.docs.size()) {
                doc = caret->documentIndex();
                if (caret->hasSelection()) {
                  start = caret->selectionStart();
                  len   = caret->selectionEnd() - start;
                } else {
                  start = caret->byteOffset();
                }
              }
              auto mx = static_cast<float>(state->mouseX);
              auto my = static_cast<float>(state->mouseY);
              if (mx <= 0.0F && my <= 0.0F) {
                if (const auto click = state->lastClickPosition()) {
                  mx = static_cast<float>(click->x);
                  my = static_cast<float>(click->y);
                }
              }
              radialMenu->openAtWindowCoords(mx, my, doc, start, len);
            });
      });
  app.commands().registerAction("pouch-toggle", "toggle pouch drawer",
                                togglePouchAction);
  app.commands().registerAction("telescope-toggle", "toggle swarm telescope",
                                toggleTelescopeAction);
  app.commands().registerAction("quotation-toggle",
                                "toggle quoted structure builder overlay",
                                toggleQuotationAction);
  app.commands().registerAction(
      "store-manager-toggle", "toggle store object manager drawer",
      [&storeObjectManager] { storeObjectManager.toggle(); });
  app.commands().registerAction(
      "evidence-case-toggle", "toggle evidence case panel",
      [&evidenceCasePanel] { evidenceCasePanel.toggle(); });
  app.commands().registerAction("physics-toggle",
                                "toggle 3-way tension spring layout physics",
                                [&links] { links.togglePhysics(); });
  app.commands().registerAction("unlock-transcopyright",
                                "unlock transcopyright span under caret",
                                unlockTranscopyrightAction);
  app.commands().registerAction("scrub-forward",
                                "step forward in microversion history",
                                [&views] { views.scrubHistory(false); });
  app.commands().registerAction("scrub-backward",
                                "step backward in microversion history",
                                [&views] { views.scrubHistory(true); });
  app.commands().registerAction("scrub-back",
                                "step backward in microversion history",
                                [&views] { views.scrubHistory(true); });
  app.commands().registerAction("transclude",
                                "transclude selection into new version",
                                [&views] { views.transcludeSelection(); });
  app.commands().registerAction("xanalink",
                                "connect selection with an xanalink",
                                [&views] { views.linkSelection(); });
  app.commands().registerAction("cancel-link", "drop link begun earlier",
                                [&views, &kineticTetherEngine] {
                                  if (kineticTetherEngine.busy())
                                    kineticTetherEngine.cancelDrag();
                                  else
                                    views.cancelLink();
                                });
  app.commands().registerAction("cancel link", "drop link begun earlier",
                                [&views, &kineticTetherEngine] {
                                  if (kineticTetherEngine.busy())
                                    kineticTetherEngine.cancelDrag();
                                  else
                                    views.cancelLink();
                                });
  app.commands().registerAction("beams",
                                "show or hide the ribbons connecting documents",
                                [&links] { links.toggle(); });
  app.commands().registerAction(
      "sworph", "bring far end of link into view on approach",
      [&links] { links.setSworph(!links.sworphing()); });
  app.commands().registerAction(
      "publish", "sign and seal opening document", [&views, &opts] {
        views.publishCurrent(opts.publishAs.empty() ? std::string{"document"}
                                                    : opts.publishAs);
      });
  app.commands().registerAction(
      "history", "list all microversions and operations to stdout",
      [&views] { views.printHistory(); });
  app.commands().registerAction("delete",
                                "delete selected range in active document",
                                [&views] { views.deleteSelection(); });
  app.commands().registerAction("page-break",
                                "insert a page break at the caret",
                                [&views] { views.insertPageBreakAtCaret(); });
  app.commands().registerAction("insert-break",
                                "insert a page break at the caret position",
                                [&views] { views.insertPageBreakAtCaret(); });
  app.commands().registerAction("onion-skin",
                                "toggle 3D onion skin visualization",
                                [&views] { views.toggleOnionSkin(); });
  app.commands().registerAction("back", "navigate to parent microversion",
                                [&views] { views.back(); });
  app.commands().registerAction("forward", "navigate to child microversion",
                                [&views] { views.forward(); });
  app.commands().registerAction("new-doc", "create new sovereign document",
                                [&views] { views.newDocument(); });
  app.commands().registerAction("open-doc",
                                "open document or system xanadoc palette",
                                [&views] { views.openDocumentPalette(); });
  app.commands().registerAction("export-osmic",
                                "export OSMIC text spool representation",
                                [&views] { views.exportOsmic(); });

  const auto dropSelectionToBench = [&views, &pouchDrawer,
                                     &session](const bool isLeft) {
    views.withCaret([&pouchDrawer, &session,
                     isLeft](RenderState &, const xanadu::Views::Where &where,
                             Caret *) {
      if (!where.hasRange) {
        std::cout << "xuzz: select text to drop onto bench first\n";
        return;
      }
      const auto docIdx   = where.doc;
      const auto storeIdx = session->storeIndexOf(docIdx);
      const auto ver      = session->versionOf(docIdx);
      const auto spans    = session->store(storeIdx)
                             .rebuild(ver, session->views()[docIdx].selection)
                             .spansFor(where.start, where.end - where.start);
      if (spans.empty()) {
        return;
      }
      const auto carried = xanadu::carrySpans(
          session->store(storeIdx), pouchDrawer.manager().store(), spans);
      if (!carried) {
        std::cout << "xuzz: " << carried.error() << "\n";
        return;
      }
      auto start      = where.start;
      const auto text = session->store(storeIdx).textOf(
          ver, session->views()[docIdx].selection);
      for (const auto &span : *carried) {
        xanadu::PouchItem item;
        item.span            = span;
        item.previewText     = text.substr(start, span.length);
        item.originVersion   = ver;
        item.originDocIndex  = docIdx;
        item.originCharStart = start;
        start += static_cast<std::uint32_t>(span.length);
        item.originCharEnd = start;
        item.originSource  = xanadu::PouchOrigin::Source{
            session->store(storeIdx).documentId().str(),
            ver,
            item.originCharStart,
            start,
            std::nullopt,
            session->views()[docIdx].selection};
        if (isLeft)
          pouchDrawer.forge().dropLeft(std::move(item));
        else
          pouchDrawer.forge().dropRight(std::move(item));
      }
      std::cout << "xuzz: dropped " << carried->size() << " spans onto clasp "
                << (isLeft ? "left" : "right") << " bench\n";
    });
  };

  const auto dropSelectionToZone = [&views, &pouchDrawer,
                                    &session](const std::string_view zoneId) {
    views.withCaret([&pouchDrawer, &session,
                     zoneId](RenderState &, const xanadu::Views::Where &where,
                             Caret *) {
      if (!where.hasRange) {
        std::cout << "xuzz: select text to drop into pouch first\n";
        return;
      }
      const auto docIdx   = where.doc;
      const auto storeIdx = session->storeIndexOf(docIdx);
      const auto ver      = session->versionOf(docIdx);
      const auto spans    = session->store(storeIdx)
                             .rebuild(ver, session->views()[docIdx].selection)
                             .spansFor(where.start, where.end - where.start);
      if (spans.empty()) {
        return;
      }
      const auto carried = xanadu::carrySpans(
          session->store(storeIdx), pouchDrawer.manager().store(), spans);
      if (!carried) {
        std::cout << "xuzz: " << carried.error() << "\n";
        return;
      }
      const auto text = session->store(storeIdx).textOf(
          ver, session->views()[docIdx].selection);
      auto start = where.start;
      for (const auto &span : *carried) {
        const auto item = pouchDrawer.manager().dropSpan(
            zoneId, span, text.substr(start, span.length),
            xanadu::PouchOrigin{
                .source = xanadu::PouchOrigin::Source{
                    session->store(storeIdx).documentId().str(), ver, start,
                    start + static_cast<std::uint32_t>(span.length),
                    std::nullopt, session->views()[docIdx].selection}});
        start += static_cast<std::uint32_t>(span.length);
        std::cout << "xuzz: dropped span into pouch zone '" << zoneId
                  << "' (item " << item.itemId << ")\n";
      }
    });
  };

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchDropLeft),
      "drop selection onto clasp homestead bench (left)",
      [dropSelectionToBench] { dropSelectionToBench(true); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchDropRight),
      "drop selection onto clasp toward bench (right)",
      [dropSelectionToBench] { dropSelectionToBench(false); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchDrop),
      "drop selection into active pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("notes"); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchDropNotes),
      "drop selection into notes pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("notes"); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchDropScratch),
      "drop selection into scratch pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("scratch"); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchDropToLinkLeft),
      "drop selection into to-link-left pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("to_link_left"); });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapPouchDropToLinkRight),
      "drop selection into to-link-right pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("to_link_right"); });

  app.commands().registerAction(
      "pouch-drop-left", "drop selection onto clasp homestead bench (left)",
      [dropSelectionToBench] { dropSelectionToBench(true); });
  app.commands().registerAction(
      "pouch-drop-right", "drop selection onto clasp toward bench (right)",
      [dropSelectionToBench] { dropSelectionToBench(false); });
  app.commands().registerAction(
      "pouch-drop", "drop selection into active pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("notes"); });
  app.commands().registerAction(
      "pouch-drop-notes", "drop selection into notes pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("notes"); });
  app.commands().registerAction(
      "pouch-drop-scratch", "drop selection into scratch pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("scratch"); });
  app.commands().registerAction(
      "pouch-drop-to-link-left", "drop selection into to-link-left pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("to_link_left"); });
  app.commands().registerAction(
      "pouch-drop-to-link-right",
      "drop selection into to-link-right pouch zone",
      [dropSelectionToZone] { dropSelectionToZone("to_link_right"); });

  const auto forgeClaspAction = [&pouchDrawer, &session, renderer] {
    renderer->runWithState([&pouchDrawer, &session, renderer](RenderState &) {
      if (!pouchDrawer.forge().canForge()) {
        std::cout << "xuzz: clasp forge requires items on "
                     "both left and right benches\n";
        return;
      }
      auto *const caret = renderer->editCaret();
      const auto docIdx = (nullptr != caret && caret->active() &&
                           caret->documentIndex() < session->views().size())
                              ? caret->documentIndex()
                              : 0U;
      if (pouchDrawer.forge().forge(*session, docIdx,
                                    pouchDrawer.manager().store())) {
        std::cout << "xuzz: forged clasp link on active document " << docIdx
                  << "\n";
      }
    });
  };
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapForgeClasp),
      "forge bilateral clasp link from items on bench", forgeClaspAction);
  app.commands().registerAction(
      "forge-clasp", "forge bilateral clasp link from items on bench",
      forgeClaspAction);

  app.commands().registerAction(
      "clear-bench", "clear items from clasp forge bench", [&pouchDrawer] {
        pouchDrawer.forge().clearLeft();
        pouchDrawer.forge().clearRight();
        std::cout << "xuzz: cleared clasp forge bench\n";
      });

  // Selected-link navigation
  using namespace xanadu::settings;
  const std::pair<std::string_view, const char *> linkActions[] = {
      {kKeymapLinkNext, "select the next link on screen"},
      {kKeymapLinkPrevious, "select the previous link on screen"},
      {kKeymapLinkMemberNext, "choose the next member on the active side"},
      {kKeymapLinkMemberPrevious,
       "choose the previous member on the active side"},
      {kKeymapLinkOccurrenceNext, "choose the next place the member appears"},
      {kKeymapLinkOccurrencePrevious,
       "choose the previous place the member appears"},
      {kKeymapLinkCross, "make the other side of the link active"},
      {kKeymapLinkEnter, "go to the chosen place"},
      {"std:xuzz/link_cancel_entry", "cancel pending endpoint entry"},
      {kKeymapLinkOrigin, "return to where the link was selected"},
      {kKeymapLinkDismiss, "put the selected link away"},
      {kKeymapActivityBack, "return to the previous visit"},
  };
  for (const auto &[name, help] : linkActions) {
    const auto command = xanadu::commandForAction(name);
    if (!command) {
      continue;
    }
    app.commands().registerAction(
        std::string(name), help, [renderer, &linkContext, command = *command] {
          renderer->runWithState([&linkContext, command](RenderState &) {
            std::ignore = linkContext.execute(command);
          });
        });
  }

  app.commands().registerAction("std:xuzz/link_directory",
                                "show or hide link directory dialog",
                                [&linkDirectory] { linkDirectory.toggle(); });
  app.commands().registerAction(
      "std:xuzz/link_directory_drawer", "toggle link directory docked drawer",
      [&linkDirectory] {
        if (linkDirectory.displayMode() ==
            xanadu::ui::DirectoryDisplayMode::Modal) {
          linkDirectory.setDisplayMode(
              xanadu::ui::DirectoryDisplayMode::DockedDrawer);
        } else {
          linkDirectory.setDisplayMode(xanadu::ui::DirectoryDisplayMode::Modal);
        }
        linkDirectory.setVisible(true);
      });

  app.commands().registerAction(
      "std:xuzz/link_controls_previous", "previous link controls page",
      [renderer, &linkPanel] {
        renderer->runWithState(
            [&linkPanel](RenderState &) { linkPanel.pageControls(-1); });
      });
  app.commands().registerAction(
      "std:xuzz/link_controls_next", "next link controls page",
      [renderer, &linkPanel] {
        renderer->runWithState(
            [&linkPanel](RenderState &) { linkPanel.pageControls(1); });
      });
  app.commands().registerAction(
      "std:xuzz/link_controls", "show link controls or return to reading",
      [renderer, &linkPanel] {
        renderer->runWithState(
            [&linkPanel](RenderState &) { linkPanel.toggleControls(); });
      });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapOverviewToggle),
      "show or hide the overview of every open page", [&renderer, &overview] {
        renderer->runWithState(
            [&overview](RenderState &) { overview.toggle(); });
      });

  // B. Zigzag & Bridging Commands
  zigzag::registerZigzagCommands(
      app.commands(), zigzagPresentation,
      {.activateFocus =
           [&keyboardPane, zigzagPresentation, &bridgeCoordinator] {
             keyboardPane.leaveZigzag(false);
             if (const auto cell = zigzagPresentation->focusCell()) {
               bridgeCoordinator.activateCell(*cell);
             }
           },
       .leave =
           [&keyboardPane, &kineticTetherEngine] {
             kineticTetherEngine.cancelDrag();
             keyboardPane.leaveZigzag(true);
           },
       .focusMoved =
           [&keyboardPane, &showZigzagFocus] {
             keyboardPane.enterZigzag();
             showZigzagFocus();
           },
       .dispatch =
           [renderer](std::function<void()> action) {
             renderer->runWithState(
                 [action = std::move(action)](RenderState &) { action(); });
           }});

  const auto startSlice = [&views, &session, &keyboardPane, &bindZigzag, &state,
                           &renderer, docSwitcher, zigzagPresentation](
                              RenderState &rState, const std::size_t storeIndex,
                              const xanadu::MicroversionId &parent) {
    auto &store = session->store(storeIndex);
    if (store.homeCell()) {
      state->showDialog(render::DiagnosticSeverity::Info,
                        "Store already has a slice",
                        "Open its existing slice to continue editing it.");
      return;
    }
    const auto version = store.sliceGenesis(parent);
    const auto *caret  = renderer->editCaret();
    const auto doc     = caret && caret->active()
                             ? std::optional{caret->documentIndex()}
                             : docSwitcher->activeDocIndex();
    if (doc && *doc < session->views().size() &&
        session->views()[*doc].storeIndex == storeIndex) {
      std::ignore = session->advanceViewAfterCommit(*doc, parent, version);
    }
    session->save(storeIndex);
    bindZigzag(rState, storeIndex, version);
    keyboardPane.enterZigzag();
    views.placeCameraWhenReady(
        [&views, &state, zigzagPresentation, placedFrames = 0]() mutable {
          if (!views.presentationTransform() || ++placedFrames < 2)
            return false;
          if (const auto centre = zigzagPresentation->focusCentre()) {
            std::scoped_lock locker(state->view);
            state->view.pos.x = centre->x;
            state->view.pos.y = centre->y;
          }
          return true;
        });
    std::cout << "xuzz: started a new slice (store " << storeIndex << ")\n";
  };
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapNewSlice),
      "start a new ZigZag slice, in a new xanadoc of its own",
      [&views, &session, &renderer, startSlice] {
        const auto storeIndex = views.newDocument();
        renderer->runWithState(
            [&session, startSlice, storeIndex](RenderState &rState) {
              startSlice(rState, storeIndex,
                         session->store(storeIndex).primaryCurrentVersion());
            });
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapNewSliceInStore),
      "add a ZigZag slice to the current document's store",
      [&views, &session, startSlice] {
        views.withCaret(
            [&session, startSlice](RenderState &rState,
                                   const xanadu::Views::Where &where, Caret *) {
              startSlice(rState, session->storeIndexOf(where.doc),
                         session->versionOf(where.doc));
            });
      });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapFocusToggle),
      "move the keyboard between the document and ZigZag",
      [&keyboardPane, &showZigzagFocus] {
        if (keyboardPane.inZigzag()) {
          keyboardPane.leaveZigzag(true);
        } else {
          keyboardPane.enterZigzag();
          showZigzagFocus();
        }
      });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapViewXanadocs), "show only xanadocs",
      [&viewCoordinator] {
        viewCoordinator.setViewMode(ViewMode::XanadocOnly);
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapViewSlices), "show only slices",
      [&viewCoordinator] {
        viewCoordinator.setViewMode(ViewMode::ZigzagOnly);
      });
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapViewBoth),
      "show xanadocs and slices together",
      [&viewCoordinator] { viewCoordinator.setViewMode(ViewMode::Unified); });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLinkAddCell),
      "add the focused cell to the pending document link",
      [&renderer, &views, &zigzagStoreIndex, &bridgeCoordinator,
       zigzagPresentation] {
        renderer->runWithState([&views, &zigzagStoreIndex, &bridgeCoordinator,
                                zigzagPresentation](RenderState &) {
          const auto *manifold = bridgeCoordinator.manifold();
          const auto cell      = zigzagPresentation->focusCell();
          if (manifold == nullptr || !cell) return;
          views.addCellToPendingLink(manifold->contentOf(*cell),
                                     zigzagStoreIndex);
        });
      });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapLinkFinish),
      "finish the pending document-to-cell link", [&renderer, &views] {
        renderer->runWithState(
            [&views](RenderState &) { views.finishCellLink(); });
      });

  std::vector<xanadu::PrimediaSpan> quotedCellSpans;
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapTranscludeCellToDoc),
      "transclude the focused cell content at the document caret",
      [&renderer, &views, &session, &zigzagStoreIndex, &bridgeCoordinator,
       zigzagPresentation, &quotedCellSpans] {
        renderer->runWithState([&views, &session, &zigzagStoreIndex,
                                &bridgeCoordinator, zigzagPresentation,
                                &quotedCellSpans](RenderState &) {
          const auto *manifold = bridgeCoordinator.manifold();
          const auto cell      = zigzagPresentation->focusCell();
          if (manifold == nullptr || !cell) return;
          const auto content = manifold->contentOf(*cell);
          if (content.empty()) {
            std::cout << "xuzz: focused cell has no content to "
                         "transclude\n";
            return;
          }
          quotedCellSpans.assign(content.begin(), content.end());
          views.transcludeSpansAtCaret(quotedCellSpans,
                                       session->store(zigzagStoreIndex));
        });
      });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapTranscludeCellToCell),
      "transclude the same content into a new connected cell",
      [&renderer, &session, &bridgeCoordinator, zigzagPresentation,
       &zigzagStoreIndex, &quotedCellSpans, &linkContext] {
        renderer->runWithState([&session, &bridgeCoordinator,
                                zigzagPresentation, &zigzagStoreIndex,
                                &quotedCellSpans, &linkContext](RenderState &) {
          if (quotedCellSpans.empty()) {
            std::cout << "xuzz: transclude cell content to a document "
                         "first\n";
            return;
          }
          if (zigzagPresentation->insertConnectedTransclusion(
                  quotedCellSpans)) {
            session->save(zigzagStoreIndex);
            bridgeCoordinator.synchronize();
            linkContext.setManifold(bridgeCoordinator.manifold(),
                                    zigzagStoreIndex,
                                    zigzagPresentation->sliceHead());
            if (const auto cell = zigzagPresentation->focusCell()) {
              std::cout << "xuzz: transcluded into new cell " << *cell << "\n";
            }
          }
        });
      });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapInsertExternRef),
      "choose a cell in another loaded slice and reference its birth",
      [&renderer, &session, &publishForm, &bindZigzag, zigzagPresentation,
       &zigzagStoreIndex, &pairedDocument] {
        renderer->runWithState([&renderer, &session, &publishForm, &bindZigzag,
                                zigzagPresentation, &zigzagStoreIndex,
                                &pairedDocument](RenderState &) {
          gleditor::Form::Field choice;
          choice.label         = "Foreign cell";
          choice.hint          = "Select a cell from another open slice";
          choice.kind          = gleditor::Form::Kind::Choice;
          choice.submitOnEnter = true;
          for (std::size_t i = 0; i < session->storeCount(); ++i) {
            if (i == zigzagStoreIndex) continue;
            const auto &foreign = session->store(i);
            if (foreign.isSystem() || !foreign.homeCell()) continue;
            const auto folded = foreign.rebuildManifold(foreign.latest());
            const auto home   = folded.home();
            const auto dims   = folded.dimsDimension();
            for (const auto &cell : folded.cells()) {
              if ((home && cell.birthOp == *home) ||
                  (dims && cell.birthOp == *dims))
                continue;
              const auto label = folded.textOf(cell.birthOp, foreign);
              choice.options.push_back(std::to_string(i) + ": cell #" +
                                       std::to_string(cell.birthOp) + " " +
                                       label.substr(0, 48));
              choice.optionValues.push_back(std::to_string(i) + ":" +
                                            std::to_string(cell.birthOp));
            }
          }
          if (choice.options.empty()) {
            std::cout << "xuzz: load another slice before adding a "
                         "foreign reference\n";
            return;
          }
          const auto localIndex = zigzagStoreIndex;
          const auto focus      = zigzagPresentation->focusCell();
          publishForm.open(
              "Reference a cell in another slice",
              "The placeholder keeps that slice's identity and the "
              "cell's original operation",
              {std::move(choice)},
              [&renderer, &session, &bindZigzag, zigzagPresentation, localIndex,
               focus, &pairedDocument](
                  const std::vector<gleditor::Form::Field> &answers) {
                if (answers.empty()) return;
                const auto selected = answers.front().answer();
                const auto colon    = selected.find(':');
                if (colon == std::string::npos) return;
                const auto foreignIndex =
                    std::stoull(selected.substr(0, colon));
                const auto foreignCell = static_cast<zigzag::CellRef>(
                    std::stoul(selected.substr(colon + 1)));
                renderer->runWithState([&session, &bindZigzag,
                                        zigzagPresentation, localIndex, focus,
                                        foreignIndex, foreignCell,
                                        &pairedDocument](RenderState &rState) {
                  if (foreignIndex >= session->storeCount() ||
                      foreignIndex == localIndex)
                    return;
                  const auto &foreign = session->store(foreignIndex);
                  const auto birth = foreign.segmentedOps().idOf(foreignCell);
                  if (!birth || birth->isZero()) return;
                  auto &local       = session->store(localIndex);
                  const auto parent = zigzagPresentation->sliceHead();
                  auto head =
                      local.registerScroll(parent, foreign.documentId().str());
                  const auto scroll = local.scrollRegistry().scrollIdForKey(
                      foreign.documentId().str());
                  if (!scroll) return;
                  const xanadu::ExternOpRef target{.scroll   = *scroll,
                                                   .produces = *birth};
                  head                   = local.makeExternRef(head, target);
                  const auto placeholder = local.placeholderForExtern(target);
                  auto folded            = local.rebuildManifold(head);
                  const auto dim         = folded.dimensionNamed("d.1", local);
                  const auto home        = folded.home();
                  if (!placeholder || !dim || !home) return;
                  const auto anchor =
                      focus && folded.contains(*focus) ? *focus : *home;
                  const auto next =
                      folded.linked(anchor, *dim, zigzag::DimVector::POS);
                  head = local.setLink(head, anchor, *dim,
                                       zigzag::DimVector::POS, *placeholder);
                  if (next && *next != *placeholder) {
                    folded = local.rebuildManifold(head);
                    head   = local.setLink(head, *placeholder, *dim,
                                           zigzag::DimVector::POS, *next);
                  }
                  if (const auto doc = pairedDocument())
                    std::ignore =
                        session->advanceViewAfterCommit(*doc, parent, head);
                  bindZigzag(rState, localIndex, head);
                  zigzagPresentation->focusCell(*placeholder);
                  session->save(localIndex);
                });
              });
        });
      });

  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapActivityForward),
      "choose one of the current visit's forward branches",
      [&renderer, &linkContext, &publishForm] {
        renderer->runWithState([&renderer, &linkContext,
                                &publishForm](RenderState &) {
          const auto choices = linkContext.forwardChoices();
          if (choices.empty()) {
            std::cout << "xuzz: no forward activity visit\n";
            return;
          }
          if (choices.size() == 1) {
            std::ignore = linkContext.execute(
                xanadu::nav::ActivityForward{.child = choices.front().id});
            return;
          }
          gleditor::Form::Field choice;
          choice.label         = "Forward visit";
          choice.hint          = "choose one saved branch";
          choice.kind          = gleditor::Form::Kind::Choice;
          choice.submitOnEnter = true;
          for (const auto &visit : choices) {
            choice.options.push_back("Visit " + std::to_string(visit.id.value) +
                                     ": " + linkContext.describe(visit.target));
            choice.optionValues.push_back(std::to_string(visit.id.value));
          }
          publishForm.open(
              "Activity Forward", "Choose a saved destination",
              {std::move(choice)},
              [&renderer, &linkContext](
                  const std::vector<gleditor::Form::Field> &answers) {
                if (answers.empty() || answers.front().answer().empty()) return;
                const auto child = xanadu::VisitId{
                    .value = std::stoull(answers.front().answer())};
                renderer->runWithState([&linkContext, child](RenderState &) {
                  std::ignore = linkContext.execute(
                      xanadu::nav::ActivityForward{.child = child});
                });
              });
        });
      });

  auto walksState = std::make_shared<
      std::pair<std::optional<xanadu::VisitId>, std::string>>();
  app.commands().registerAction(
      std::string(xanadu::settings::kKeymapWalks),
      "preview, restore, reference and annotate saved walks",
      [&app, &renderer, &linkContext, &publishForm, walksState] {
        renderer->runWithState([&app, &renderer, &linkContext, &publishForm,
                                walksState](RenderState &) {
          xanadu::openWalksForm(
              publishForm, linkContext.walkEntries(),
              walksState->first ? walksState->first
                                : linkContext.currentVisit(),
              [&linkContext](const xanadu::OccurrenceSite &site) {
                return linkContext.describe(site);
              },
              [&app, &renderer, &linkContext,
               walksState](xanadu::WalksAction action) {
                renderer->runWithState([&app, &linkContext, walksState,
                                        action =
                                            std::move(action)](RenderState &) {
                  walksState->first = action.visit;
                  switch (action.kind) {
                  case xanadu::WalksActionKind::Enter:
                    if (linkContext.execute(
                            xanadu::nav::EnterVisit{action.visit})) {
                      walksState->second.clear();
                      return;
                    }
                    walksState->second =
                        "Unavailable saved visit. Close Walks to keep reading, "
                        "or choose another visit.";
                    break;
                  case xanadu::WalksActionKind::Preview:
                    walksState->second = linkContext.previewVisit(action.visit);
                    break;
                  case xanadu::WalksActionKind::Reference:
                    walksState->second =
                        linkContext.referenceVisit(action.visit)
                            ? "Visit reference saved."
                            : "Unavailable visit.";
                    break;
                  case xanadu::WalksActionKind::Annotate:
                    walksState->second = linkContext.annotateVisit(
                                             action.visit, action.annotation)
                                             ? "Annotation saved."
                                             : "Choose a known visit and enter "
                                               "a nonempty annotation.";
                    break;
                  }
                  std::ignore = app.commands().run(
                      std::string(xanadu::settings::kKeymapWalks));
                });
              },
              walksState->second);
        });
      });

  // C. View Mode Toggling Commands
  app.commands().registerAction(
      "std:xuzz/cycle_view_mode",
      "cycle view mode (Unified <-> Xanadoc <-> ZigZag)",
      [&viewCoordinator] { viewCoordinator.cycleViewMode(); });
  app.commands().registerAction(
      "std:xuzz/view_unified",
      "switch to Unified view (Xanadoc + ZigZag bridge)",
      [&viewCoordinator] { viewCoordinator.setViewMode(ViewMode::Unified); });
  app.commands().registerAction(
      "std:xuzz/view_xanadoc", "switch to Xanadoc Only view (ZigZag suspended)",
      [&viewCoordinator] {
        viewCoordinator.setViewMode(ViewMode::XanadocOnly);
      });
  app.commands().registerAction(
      "std:xuzz/view_zigzag", "switch to ZigZag Only view (Hypergrid centered)",
      [&viewCoordinator] {
        viewCoordinator.setViewMode(ViewMode::ZigzagOnly);
      });

  // D. Scope & Keyboard Routing
  app.commands().setScopeResolver(
      [&keyboardPane] { return keyboardPane.scope(); });
  state->documentTakesText = [&keyboardPane] {
    return !keyboardPane.inZigzag();
  };
  zigzagPresentation->accessibilityActivated = [&keyboardPane] {
    keyboardPane.enterZigzag();
  };
  zigzagPresentation->setHasKeyboard(keyboardPane.inZigzag());
  keyboardPane.setChangeHandler([zigzagPresentation, &session, &renderer,
                                 docSwitcher,
                                 &satelloidOverlay](const bool zigzagHas) {
    satelloidOverlay.setEndpointPreviewVisible(!zigzagHas);
    if (zigzagHas) {
      const auto *caret = renderer->editCaret();
      const auto doc    = caret && caret->active()
                              ? std::optional{caret->documentIndex()}
                              : docSwitcher->activeDocIndex();
      if (doc) session->flushUncommitted(*doc);
    }
    zigzagPresentation->setHasKeyboard(zigzagHas);
  });
  for (const auto &command : std::vector(app.commands().all())) {
    app.commands().setScope(command.name,
                            std::string(xanadu::keymapScope(command.name)));
  }

  const auto showKeyHints = [&app, &renderer, zigzagPresentation] {
    auto [here, elsewhere] = zigzag::zigzagKeyHints(
        app.commands(), xanadu::settings::kKeymapFocusToggle);
    renderer->runWithState([zigzagPresentation, here = std::move(here),
                            elsewhere = std::move(elsewhere),
                            axes      = zigzag::zigzagAxesKey(app.commands())](
                               RenderState &) mutable {
      zigzagPresentation->setKeyHints(std::move(here), std::move(elsewhere));
      zigzagPresentation->setAxesKeyHint(std::move(axes));
    });
  };

  const auto applyTypography = [state](const xanadu::UIConfig &config) {
    state->uiScale           = config.uiScale;
    state->fontScale         = config.uiFontScale;
    state->uiSafeMarginShare = config.uiSafeMarginShare;
    state->uiTheme.store(
        std::make_shared<const gleditor::ui::Theme>(config.uiTheme));
  };

  // 8. System Store Change Watcher Callback
  session->setSystemDocChangedCallback(
      [&app, radialMenu, docSwitcher, &pouchDrawer, &links, &map, &linkPanel,
       &views, &overview, &storeObjectManager, &evidenceCasePanel,
       &quotationOverlay, &swarmTelescope, &satelloidOverlay,
       &kineticTetherOverlay, &wireframeHullOverlay, readablePx, &session,
       zigzagPresentation, &bridgeCoordinator, &showKeyHints, state,
       applyTypography,
       &opts](const xanadu::SystemDocKind kind, const xanadu::Store &store) {
        std::cout << "xuzz: system doc updated (" << xanadu::systemDocUri(kind)
                  << ")\n";
        const auto model = xanadu::SystemStoreModel::fromStore(store);
        if (!model.isValid()) {
          std::cerr << "xuzz: rejecting invalid system store "
                    << xanadu::systemDocUri(kind) << ": "
                    << model.validationError() << "\n";
          return;
        }
        switch (kind) {
        case xanadu::SystemDocKind::Keymap: {
          const auto vHost =
              zigzagPresentation ? zigzagPresentation->vortexHost() : nullptr;
          state->focusManager.setGlobalCommandAllowList(
              xanadu::KeymapConfig::fromStore(store).modalGlobalCommands);
          applyKeymap(app.commands(), store, zigzagPresentation, vHost);
          showKeyHints();
          break;
        }
        case xanadu::SystemDocKind::Settings: {
          const auto settings = xanadu::SettingsConfig::fromStore(store);
          session->setAutoSave(std::chrono::seconds(settings.autoSaveSeconds));
          state->documentPalette.store(std::make_shared<const DocumentPalette>(
              DocumentPalette{.paper = settings.pagePaperColour,
                              .ink   = settings.pageInkColour}));
          if (auto vHost = zigzagPresentation->vortexHost()) {
            vHost->loadConfigFromStore(store);
          }
          break;
        }
        case xanadu::SystemDocKind::Layout: {
          const auto layout = xanadu::LayoutConfig::fromStore(store);
          views.setReadableTextPx(readablePx(layout.readableTextPx));
          links.setReadableTextPx(readablePx(layout.readableTextPx));
          links.setVisible(layout.xanalinkRibbons);
          links.setBeamConfig(layout.beams);
          links.tensionEngine().setParams(layout.physics.toTensionParams());
          pouchDrawer.setDockSide(layout.pouchDock == xanadu::PouchDock::Left
                                      ? xanadu::PouchDrawer::DockSide::Left
                                      : xanadu::PouchDrawer::DockSide::Right);
          zigzagPresentation->setPresentationConfig(layout.zigzag);
          bridgeCoordinator.applyConfig(layout.bridge);
          break;
        }
        case xanadu::SystemDocKind::UI: {
          const auto uiCfg = xanadu::UIConfig::fromStore(store);
          applyTypography(uiCfg);
          radialMenu->setConfig(uiCfg.radialMenu);
          linkPanel.setConfig(uiCfg.linkPanel);
          overview.setConfig(uiCfg.overview);
          pouchDrawer.setConfig(uiCfg.pouchPanel);
          storeObjectManager.setConfig(uiCfg.storePanel);
          evidenceCasePanel.setPresentationConfig(uiCfg.evidenceModal);
          satelloidOverlay.setConfig(uiCfg.satelloidCard);
          kineticTetherOverlay.setConfig(uiCfg.tetherCard);
          kineticTetherOverlay.setTetherConfig(uiCfg.tether);
          wireframeHullOverlay.setConfig(uiCfg.hullCard);
          quotationOverlay.setConfig(uiCfg.quotationModal);
          swarmTelescope.setConfig(uiCfg.telescopeModal);
          map.setConfig(uiCfg.hypertimeModal);
          docSwitcher->setVisible(uiCfg.tabBarVisible);
          map.setVisible(opts.mapVisible || uiCfg.hypertimeMapVisible);
          break;
        }
        case xanadu::SystemDocKind::Pouches:
        case xanadu::SystemDocKind::Count:
          break;
        }
      });

  // Apply active system doc configurations at launch
  xanadu::warnUnknownVagentKeys(xanadu::SystemStoreModel::fromStore(
      session->systemStore(xanadu::SystemDocKind::Settings)));
  {
    const auto settings = xanadu::SettingsConfig::fromStore(
        session->systemStore(xanadu::SystemDocKind::Settings));
    session->setAutoSave(std::chrono::seconds(settings.autoSaveSeconds));
    state->documentPalette.store(
        std::make_shared<const DocumentPalette>(DocumentPalette{
            .paper = settings.pagePaperColour, .ink = settings.pageInkColour}));
    const auto kmIdx = session->systemStoreIndex(xanadu::SystemDocKind::Keymap);
    const auto &kmStore = session->store(kmIdx);
    state->focusManager.setGlobalCommandAllowList(
        xanadu::KeymapConfig::fromStore(kmStore).modalGlobalCommands);
    if (kmStore.opCount() > 0) {
      const auto vHost =
          zigzagPresentation ? zigzagPresentation->vortexHost() : nullptr;
      applyKeymap(app.commands(), kmStore, zigzagPresentation, vHost);
    }
    showKeyHints();
    const auto uiIdx    = session->systemStoreIndex(xanadu::SystemDocKind::UI);
    const auto &uiStore = session->store(uiIdx);
    if (uiStore.opCount() > 0) {
      const auto uiCfg = xanadu::UIConfig::fromStore(uiStore);
      applyTypography(uiCfg);
      radialMenu->setConfig(uiCfg.radialMenu);
      linkPanel.setConfig(uiCfg.linkPanel);
      overview.setConfig(uiCfg.overview);
      pouchDrawer.setConfig(uiCfg.pouchPanel);
      storeObjectManager.setConfig(uiCfg.storePanel);
      evidenceCasePanel.setPresentationConfig(uiCfg.evidenceModal);
      satelloidOverlay.setConfig(uiCfg.satelloidCard);
      kineticTetherOverlay.setConfig(uiCfg.tetherCard);
      kineticTetherOverlay.setTetherConfig(uiCfg.tether);
      wireframeHullOverlay.setConfig(uiCfg.hullCard);
      quotationOverlay.setConfig(uiCfg.quotationModal);
      swarmTelescope.setConfig(uiCfg.telescopeModal);
      map.setConfig(uiCfg.hypertimeModal);
      docSwitcher->setVisible(uiCfg.tabBarVisible);
      map.setVisible(opts.mapVisible || uiCfg.hypertimeMapVisible);
    }
    const auto loIdx = session->systemStoreIndex(xanadu::SystemDocKind::Layout);
    const auto &loStore = session->store(loIdx);
    if (loStore.opCount() > 0) {
      const auto loCfg = xanadu::LayoutConfig::fromStore(loStore);
      views.setReadableTextPx(readablePx(loCfg.readableTextPx));
      links.setReadableTextPx(readablePx(loCfg.readableTextPx));
      links.setVisible(loCfg.xanalinkRibbons);
      links.setBeamConfig(loCfg.beams);
      links.tensionEngine().setParams(loCfg.physics.toTensionParams());
      pouchDrawer.setDockSide(loCfg.pouchDock == xanadu::PouchDock::Left
                                  ? xanadu::PouchDrawer::DockSide::Left
                                  : xanadu::PouchDrawer::DockSide::Right);
      zigzagPresentation->setPresentationConfig(loCfg.zigzag);
      bridgeCoordinator.applyConfig(loCfg.bridge);
    }
  }

  if (!opts.quiet) {
    std::cout << "xuzz commands:\n" << app.commands().helpText();
  }

  renderer->setShutdownHook(
      [&views](RenderState &) { views.keepFinalPlace(); });

  // 9. Run application loop
  const auto status = app.run();

  // 10. Persistence & Exit Cleanup
  {
    auto place              = views.finalPlace();
    place.zigzagStore       = session->path(zigzagStoreIndex);
    place.zigzagVersion     = zigzagPresentation->sliceHead().str();
    place.zigzagFocus       = zigzagPresentation->focusCell();
    place.zigzagHasKeyboard = keyboardPane.inZigzag();
    if (const auto selected = linkContext.selection()) {
      place.link = xanadu::LinkVisitContext{.key    = selected->key,
                                            .active = selected->active,
                                            .left   = selected->left,
                                            .right  = selected->right,
                                            .origin = selected->origin};
    }
    session->rememberPlace(place);
  }
  session->saveAll();
  bool retentionFailed = false;
  for (const auto &result : session->waitForContentRetention()) {
    if (!result.outcome) {
      retentionFailed = true;
      GLEDITOR_LOG_WARN("xuzz.publication",
                        "Draft saved; offline quotation retention failed: {}",
                        result.outcome.error());
    }
  }
  if (opts.exportOsmic) {
    session->saveOsmicTextAll();
  }
  if (!opts.dumpPermascrollPath.empty()) {
    session->dumpPermascroll(opts.dumpPermascrollPath);
  }
  return retentionFailed ? 1 : status;
}

} // namespace xuzz
