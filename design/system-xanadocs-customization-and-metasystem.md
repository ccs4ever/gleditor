# System Xanadocs for Universal Customization & Metasystem State

> **Owner ruling 2026-12-23:** "every system store should abandon the xanadoc representation in
> favor of a zigzag slice." Below, "System Xanadoc" names a system store, which is a ZigZag slice
> and nothing else: the text page (Schema and Purpose, Notes) this document once describes is
> retired. See §3.4 and §6.1.

## 1. Executive Summary & The Nelsonian Metasystem Principle

In classical computing environments, a rigid boundary separates "documents" (user data) from
"configuration" (application preferences, keybindings, window coordinates, themes). Settings are
relegated to ad-hoc text files (`.yaml`, `.json`, `.toml`), hidden dotfiles (`~/.config/`), or
proprietary system registries. These configuration silos suffer from the exact pathologies Theodor
Holm Nelson diagnosed in conventional computing:

- **No Hypertime History**: A typo or accidental override destroys previous settings. Reverting
  requires manual backups or deleting corrupted files.
- **No Character-Level Provenance**: Settings lack cryptographic authorship, timestamps, or commit
  ancestry.
- **No Universal Intertwingularity / Transclusion**: Sharing a keybinding profile or theme between
  machines or teammates requires out-of-band file copying rather than native transclusion.
- **Artificial Duality**: The artificial split between "data" and "code/preferences" is eliminated
  in Xanadu.

```
       +-------------------------------------------------------------------------+
       |                         User Permascroll (BEP 46)                       |
       +-------------------------------------------------------------------------+
             |                         |                         |
             v                         v                         v
     +---------------+         +---------------+         +---------------+
     |  User Xanadoc |         |  User Xanadoc |         | System Xanadoc|
     |   (Essay A)   |         |   (Notes B)   |         |  (system://)  |
     +---------------+         +---------------+         +---------------+
             |                         |                         |
       [Content Spans]           [Content Spans]         [Metasystem Spans]
             |                         |                         |
             |                         |                         +--> Keymap
             |                         |                         +--> Settings & Fonts
             |                         |                         +--> Notification Origin
             +-------------------------+-------------------------+--> Pouches / Drop Zones
```

In `gleditor` and `xuzz`, **anything customizable is a System Xanadoc**. A **System Xanadoc** is an
append-only, content-addressed, microversioned document (`Store`) whose concatext and links encode
metasystem state. Changing a keybinding, resizing UI text, repositioning notification toasts, or
docking a drawer is not an ephemeral mutation of a struct in memory: it is an OSMIC operation
(`OpKind::Insert` / `OpKind::Erase` / `OpKind::Transclude`) producing a new microversion in
hypertime.

______________________________________________________________________

## 2. The Core System Xanadocs & Schemas

`xuzz` organizes metasystem state into five canonical System Xanadocs:

```
+-------------------+-------------------------------------------------------------------+
| System Xanadoc    | Functional Purpose & Metasystem State Managed                     |
+-------------------+-------------------------------------------------------------------+
| system://keymap   | Command scancodes, modifier masks, action names, and help text.   |
| system://settings | UI font families, text sizes, document typography, color themes.  |
| system://layout   | Spatial 3D coordinates, notification spawn anchors, drawer docks. |
| system://ui       | Visibility toggles for HUD chips, beams, hypertime DAG, and tabs. |
| system://pouches  | Partitioned drop zones, user labels, colors, and ghost spanables. |
+-------------------+-------------------------------------------------------------------+
```

### 2.1 `system://keymap` (Command & Keyboard Actions)

Traditional keymap tables are statically compiled or read from static JSON. In `xuzz`, all keymaps
across the application (and its compatibility entry points) are merged into the sovereign
`system://keymap` live xanadoc.

#### Canonical Format

The concatext is human-readable, standard OSMIC declarative text:

```yaml
# Xuzz Sovereign Keymap Specification
quit: Ctrl+Q # save and close
new-doc: Ctrl+N # create new sovereign document bound to permascroll
open-doc: Ctrl+O # spatial document open palette
save: Ctrl+S # save or preserve document
close: Ctrl+W # close active document
forward: Ctrl+Shift+N # step forward in hypertime history
scrub-forward: Ctrl+] # scrub forward along primary timeline
scrub-back: Ctrl+[ # scrub backward along primary timeline
transclude: Ctrl+T # transclude active selection
xanalink: Ctrl+L # mark anchor for xanalink
cancel-link: Ctrl+Shift+L # cancel pending xanalink
beams: Ctrl+K # toggle visual link ribbons and transclusion prisms
sworph: Ctrl+Shift+K # toggle sworphing document transport
publish: Ctrl+Shift+S # seal and publish active version
history: Ctrl+P # dump hypertime history
map: Ctrl+M # toggle hypertime DAG visualizer
radial-menu: Space # trigger 3D marking menu on selection
pouch-drawer: Ctrl+D # toggle spatial pouch drawer
```

#### Dynamic Hot-Reload

- `gleditor::CommandTable` is initialized from `system://keymap`.
- When an edit is made (either through a settings UI form or by editing the `system://keymap`
  document directly), `CommandTable::rebind()` parses the text and updates the event dispatch lookup
  table in $< 1\,\mu\text{s}$.
- Because the bindings are in a Xanadoc, a user who accidentally overrides an essential key can
  simply scrub backward (`Ctrl+[` or historical travel) to restore the previous keymap!

______________________________________________________________________

### 2.2 `system://settings` (Typography, Sizes & Color Themes)

Controls the typographic hierarchy and visual aesthetics across the entire rendering pipeline.

#### Canonical Format

```yaml
# Xuzz Typographic & Theme Settings
ui.font.family: Sans
ui.font.size: 11
ui.font.tab_bar: Sans 10
ui.font.map: Sans 11
ui.font.radial_menu: Sans 12
doc.default_font: Sans 12
doc.line_height_multiplier: 1.25
render.theme: obsidian
theme.background: 0x14171DFF
theme.page_background: 0x1E222BFF
theme.text_normal: 0xE6EDF3FF
theme.transclusion_gold: 0xF59E0BFF
theme.link_cyan: 0x06B6D4FF
```

#### Render Thread Synchronization

- When `ui.font.size` or `ui.font.family` changes, `FontManager` resolves new `FontFace` instances
  and updates `DocumentSwitcher`, `FloatingToolbar3D`, `ToastOverlay`, and `HypertimeMap`.
- Text reflow is handled smoothly through `TextLayout` height-budgeted slicing without dropping
  frames.

______________________________________________________________________

### 2.3 `system://layout` (Spatial Geometry & Notification Coordinates)

Defines the physical layout of 3D document cosmos, floating overlays, and notification toasts. The
proposed [ZigZag window layout system](zigzag-window-layout-system.md) extends this scalar
configuration into a component graph; the YAML-shaped example below is historical exposition, not
the current store loader.

#### Canonical Format

```yaml
# Spatial Coordinates & Toast Overlay Parameters
notifications.anchor: top-right # [top-right, top-left, bottom-right, bottom-left, top-center]
notifications.offset_x: 24.0
notifications.offset_y: 48.0
notifications.max_visible: 5
notifications.lifetime_seconds: 6.0
notifications.fade_duration_seconds: 0.25

document_row.spacing_x: 70.0
document_row.depth_step_z: -45.0
document_row.background_depth_z: -80.0

pouch_drawer.dock: right # [left, right]
pouch_drawer.width: 340.0
pouch_drawer.depth_z: 12.0
```

#### Dynamic Toast Positioning

In `ToastOverlay::draw()`, instead of hardcoded `marginX = 12.0F` and `marginY = 12.0F`, the overlay
queries the active `LayoutConfig` derived from `system://layout`:

- **`top-right`**: $X = \text{screenWidth} - \text{width} - \text{offset}_X$,
  $Y = \text{screenHeight} - \text{offset}_Y - \text{stackHeight}$.
- **`bottom-right`**: $X = \text{screenWidth} - \text{width} - \text{offset}_X$,
  $Y = \text{offset}_Y$.
- **`top-left`**: $X = \text{offset}_X$,
  $Y = \text{screenHeight} - \text{offset}_Y - \text{stackHeight}$.
- **`bottom-left`**: $X = \text{offset}_X$, $Y = \text{offset}_Y$.

______________________________________________________________________

### 2.4 `system://ui` (Viewport Topology & Overlay Flags)

Maintains the user's active interface state and overlay visibility.

#### Canonical Format

```yaml
# Viewport Overlays & State
overlays.switcher_visible: true
overlays.map_visible: false
overlays.beams_visible: true
overlays.sworph_enabled: false
overlays.pouch_drawer_visible: false
overlays.radial_menu_enabled: true
```

______________________________________________________________________

### 2.5 `system://pouches` (Drop Zones & Transclusion Clasps)

As detailed in `design/xudu-pouch-drawer-and-clasp-bench.md`, backs the Pouch Drawer's drop zones:

- Drop zone labels (e.g. `"To Link"`, `"Notes for Later"`, `"Scratch"`).
- User-selected background tints for visual grouping.
- Ghost spanables transcluded into each zone with full Nelsonian character-level provenance.

______________________________________________________________________

## 3. Hypertime Mechanics for Metasystem State

### 3.1 The OSMIC Advantage for Configuration

| Capability            | Classical Config Files (`.json`/`.yaml`) | System Xanadocs (`system://`)                             |
| :-------------------- | :--------------------------------------- | :-------------------------------------------------------- |
| **History & Undo**    | None (overwritten in place)              | Full OSMIC DAG (every microversion preserved)             |
| **Branching**         | Manual Git branch of dotfiles            | Native hypertime branching (try experimental keymap)      |
| **Recovery**          | Delete file and hope for defaults        | Step backward in hypertime (`session.scrubBackward`)      |
| **Multi-Device Sync** | Third-party cloud sync / conflict files  | BitTorrent v2 Merkle piece stability via BEP 46           |
| **Collaboration**     | Complex merge conflicts                  | Zero-copy span transclusions and format links             |
| **Provenance**        | File modification timestamp              | Ed25519 signature + author fingerprint (X.509 delegation) |

### 3.2 Hypertime Scrubbing of Settings

Because a System Xanadoc is an instance of `xanadu::Store`:

```cpp
// Scrub the keymap back 3 revisions to undo an erroneous binding:
auto &keymapStore = session.systemStore(SystemDocKind::Keymap);
auto history = keymapStore.allVersions();
if (history.size() >= 4) {
  auto targetVersion = history[history.size() - 4];
  session.repointSystemDoc(SystemDocKind::Keymap, targetVersion);
}
```

### 3.3 Author-Selectable Current Versions & Head Repointing

In classical version control (like Git), "HEAD" is a single pointer, while branches are named refs.
In classical Xanadu, `Store::latest()` fell back to the chronological tip with the greatest
MicroversionId. However, an author often maintains **multiple parallel states considered current**
(e.g. English Edition and French Edition, or Draft vs. Published Edition).

To reflect authentic Xanadulogical reality:

1. **Author-Selectable Set of Current Versions (`currentVersions`)**:

   - Every `xanadu::Store` maintains an explicit, author-designated set of microversions considered
     active or current:

     $$
     \text{currentVersions} = \{v_1, v_2, \dots, v_k\} \subseteq \text{allVersions}
     $$

   - When a xanadoc is opened without specifying an exact microversion, all members of
     `currentVersions` are opened side-by-side as parallel active views.

   - Persisted in the `current` section of the store's side-table container, `store.tables`, beside
     the scroll registry and the link table. It was a `current.yaml` of its own until migration step
     13 of [`store-slice-convergence.md`](store-slice-convergence.md); the shape below is what that
     section encodes, not a file that still exists:

     ```yaml
     # Current active versions designated by the author
     current:
       - "1.4"
       - "1.2.1"
     ```

1. **System Xanadocs Constraint ($N = 1$ Active Head)**:

   - For all System Xanadocs (`system://keymap`, `system://settings`, `system://layout`,
     `system://ui`), the set of current versions is strictly constrained to **exactly one version**:

     $$
     |\text{currentVersions}| = 1
     $$

   - This single current version represents the **active live configuration** evaluated by the
     engine.

1. **Arbitrary Hypertime Repointing**:

   - The author can repoint a System Xanadoc's current version to **any past or alternate
     microversion in its history** at will:

     ```cpp
     store.repointCurrentVersion(targetMicroversion);
     ```

   - **Non-Destructive Time Travel**: Repointing changes the active head pointer without erasing
     downstream operations. If an author scrubs their keybindings back to state `1.1` to test a
     legacy profile, operations `1.2`, `1.3`, and branches `1.1.1` remain fully preserved in the
     operations spool. The author can repoint forward or branch into a new configuration at any
     time.

   - **Live Subsystem Notification**: When `repointCurrentVersion` is called on a system store, it
     triggers the registered `onCurrentVersionChanged` observer, instantly recompiling keybindings,
     recalculating toast layout vectors, or updating UI font descriptions without restarting the
     process.

### 3.4 First-Class Introspection: Opening & Editing System Stores Live

Owner ruling 2026-12-23: every system store is represented only as a ZigZag slice. The text page
that earlier builds put beside the slice (a "Schema and Purpose" page and a "Notes" page) is
retired. System stores still operate headlessly behind the scenes, and are **fully openable,
inspectable, and editable** as slices. In Nelsonian architecture, there are no black boxes.

1. **Zero Special-Cased Dialogs**:

   - An author opens any system store (`system://keymap`, `system://settings`, `system://layout`,
     `system://ui`, `system://pouches`) through the open-document command (`Ctrl+O`), the
     `--system-doc` option, a link, or a saved session that had one open. Every route lands on the
     store's slice with the keyboard in ZigZag; none shows a page, and none builds a replacement
     panel or list.
   - `Session::viewOpened` selects the slice structure for a system store, so the view of a store
     that an earlier build wrote (with its page) shows no text either. The old page stays in the
     append-only store, unused. If its text differs from what the generator wrote (more than the two
     inserts and one break), one `xuzz.system` warning names the store kind, without the text.

1. **Interactive Live Editing & Hot Reload**:

   - A setting's value, group and Notes are cells; editing one appends to the author's
     `UserPermascroll` and records an operation in the system store.
   - Because it is a system store, the current version automatically advances with each edit
     ($|currentVersions| = 1$), and the engine hot-reloads the updated settings.

1. **Hypertime Scrubbing as Live Config Time Travel**:

   - Stepping the store's history repoints the active configuration to that historical state, and
     stepping forward returns to newer configurations without data loss.

### 3.5 Version Annotations Mapping: Aliases, Descriptions & Semantic Tags

Raw numerical microversion identifiers (e.g. `1`, `1.4`, `1.2.1`) are precise for content addressing
and DAG reconstruction, but human cognition requires semantic tags, descriptions, and aliases. All
xanadocs support an explicit version mapping, kept in the `versions` section of `store.tables`. It
was a `versions.yaml` until migration step 13; the YAML below describes the fields that section
carries rather than a file on disk, and `xudu-dump --section=versions` is what renders them:

```yaml
# Xuzz Microversion Annotations & Aliases
version: "1.0"
alias: "genesis"
description: "Initial author seeding from permascroll"
tag: "milestone"

version: "1.4"
alias: "release-1.0"
description: "Final published edition with complete quotations"
tag: "release"

version: "1.3.1"
alias: "vim-keys"
description: "Vim modal editing profile transcluded from community scroll"
tag: "keymap-preset"
```

1. **Human-Readable Alias Resolution**:
   - Calling `store.resolveAlias("release-1.0")` returns `MicroversionId{"1.4"}` in $O(1)$.
   - Commands, CLI arguments (e.g. `--at vim-keys`), and UI open palettes can reference versions by
     alias instead of raw microversion numbers.
1. **Context-Rich Spatial Open Palette (`Ctrl+O`)**:
   - The palette displays discovered stores with their active alias and description:
     `"Xuzz Keymap [vim-keys] - Vim modal navigation profile (12 versions, 1.8 KB)"`
     `"Project Alpha [release-1.0] - Official publication edition (42 versions, 15.6 KB)"`
1. **Tab Bar & Document Titles**:
   - When an open version carries an alias, `DocumentSwitcher` renders the human-readable alias
     (e.g. `Doc 1: release-1.0` or `⚙ system://keymap [vim-keys]`).
1. **Hypertime Map Nodes**:
   - Nodes in `HypertimeMap` and the Stage 3 branching DAG display their alias chips directly on the
     visualization canvas, and hover tooltips render the full description string.

______________________________________________________________________

## 4. Swarm Distribution & Transclusion of Presets

### 4.1 Sharing Keymaps & Presets as First-Class Scrolls

A user or community member can publish a specialized keymap or UI theme as a standard sealed
xanadoc:

- Example: Alice publishes `vim_bindings.xanadoc` (salt: `vim-keys`).

- Bob wants Vim bindings in `xuzz`. In Bob's `system://keymap`, rather than copying and pasting
  text, Bob **transcludes** the keymap from Alice's scroll:

  ```math
  \text{transclude}(\text{dest}=\text{Bob's } system://keymap, \text{src}=\text{Alice's } vim\text{-keys})
  ```

- If Alice publishes an improvement to `vim-keys`, Bob's `xuzz` automatically receives the update
  via BitTorrent swarm!

- If Bob wants to override a single key (e.g. keep `Ctrl+Q` for quit instead of `:q`), Bob inserts
  an override op into his local `system://keymap` branch. The transcluded base remains intact while
  Bob's local customization sits cleanly atop it.

______________________________________________________________________

## 5. C++23 Architecture & Class Structure

### 5.1 `SystemDocKind` & `SystemDocRegistry`

In `apps/common/ui/xanadoc/session.hpp`:

```cpp
namespace xanadu {

enum class SystemDocKind : std::uint8_t {
  Keymap,
  Settings,
  Layout,
  UI,
  Pouches,
  Count
};

constexpr std::string_view systemDocUri(SystemDocKind kind) {
  switch (kind) {
  case SystemDocKind::Keymap:   return "system://keymap";
  case SystemDocKind::Settings: return "system://settings";
  case SystemDocKind::Layout:   return "system://layout";
  case SystemDocKind::UI:       return "system://ui";
  case SystemDocKind::Pouches:  return "system://pouches";
  default:                      return "system://unknown";
  }
}

} // namespace xanadu
```

### 5.2 Storage & Memory Model

- System Xanadocs reside on disk in `$XDG_DATA_HOME/xuzz/system/<name>.xanadoc/` (e.g.
  `~/.local/share/xuzz/system/keymap.xanadoc/`).
- If no system store exists on disk, `Session` automatically initializes one using the author's
  `UserPermascroll` and writes default canonical primedia and initial ops.
- System stores are loaded into `Session::stores` with `isSystem = true` so they do not appear in
  the normal document row unless explicitly inspected in a "Settings View".
- Access to active settings is cached in lightweight memory structures (`ParsedKeymap`,
  `LayoutConfig`, `ThemeConfig`) updated on every system store epoch change.

### 5.3 `Store` Current Versions & Version Annotations API

In `apps/common/xanadu/store.hpp`:

```cpp
struct VersionAnnotation {
  std::string alias;
  std::string description;
  std::string tag;
  std::string timestamp;
};

class Store : public SpanReader {
public:
  // -- Current Versions (Author-Designated Heads) --------------------------
  [[nodiscard]] const std::vector<MicroversionId> &currentVersions() const;
  [[nodiscard]] MicroversionId primaryCurrentVersion() const;
  void setCurrentVersions(std::vector<MicroversionId> versions);
  void repointCurrentVersion(const MicroversionId &version);
  void addCurrentVersion(const MicroversionId &version);
  void removeCurrentVersion(const MicroversionId &version);

  // -- Version Annotations & Aliases --------------------------------------
  void setVersionAnnotation(const MicroversionId &id, VersionAnnotation annotation);
  [[nodiscard]] std::optional<VersionAnnotation> versionAnnotation(const MicroversionId &id) const;
  [[nodiscard]] std::optional<MicroversionId> resolveAlias(std::string_view alias) const;
  [[nodiscard]] std::string displayName(const MicroversionId &id) const;
  [[nodiscard]] const std::map<MicroversionId, VersionAnnotation> &allVersionAnnotations() const;

private:
  std::vector<MicroversionId> currentVersions_;
  std::map<MicroversionId, VersionAnnotation> versionAnnotations_;
  std::map<std::string, MicroversionId> aliasIndex_;
};
```

- When `store.save(directory)` executes, it writes both as sections of `store.tables`, in the same
  call that writes the scrolls and the links — so a store cannot be half-written with its operations
  saved and its heads lost.
- When `store.load(directory)` executes, it reads them back from that container. If empty or
  unwritten, it falls back to `{latest()}` and empty annotations. A directory still holding a
  `current.yaml` or `versions.yaml` is refused by name rather than read.
- For system stores, `repointCurrentVersion` validates that $|currentVersions| = 1$ and notifies
  `Session` of the active configuration change.
- A system xanadoc this build cannot read is moved aside and regenerated rather than refused —
  `Session::systemStoreIndex()` catches every typed refusal a store shape can raise, because the
  program writes these for itself and would otherwise refuse to start over its own scaffolding. A
  document the *user* named is never treated that way.

### 5.4 Interactive Performance Envelope

- Reading active layout offsets or keybindings during a frame is an $O(1)$ memory lookup.
- Metasystem ops are only parsed when a system store is edited, costing $< 50\,\mu\text{s}$.
- Zero allocations occur on the render thread during frame submission.

______________________________________________________________________

## 6. Sovereign System Store Architecture

### 6.1 Retired: The Xanadoc ⟷ Zigzag Bridge (`zz_system_projector`)

An earlier design (Stage 3 of the roadmap in §7) projected system configuration through a **Zigzag
multidimensional slice** (`d.config`/`d.schema`/`d.notes` ranks in a `ZzStructureDocument`) as the
declared "canonical spatial ground truth," with a 3-page xanadoc (config text, schema text, notes
text, joined by "butterfly" comment links) as its linearized projection --
`zigzag::projectSystemSliceToStore`/`projectSystemStoreToSlice`
(`apps/common/xanadu/zigzag/zz_system_projector.hpp/.cpp`), driven by a hand-rolled `key: "value"`
line parser reading Page 1's text back into settings.

Removed 2026-09-17: an audit found this bridge had no caller anywhere in the running application
(not `apps/xuzz`, not any CLI tool) -- `initializeSystemStoreFromSlice`, its one wrapper in
`system_docs.cpp`, was itself called only by the projector's own dedicated test. The
`SystemStoreModel`/10-dimension cell mechanism described in §6.2 below had already fully superseded
it as the actual settings implementation; the bridge was leftover scaffolding from before that
mechanism existed, never wired up to anything once it did, and its design section here was never
updated to say so. Also removed: the now-parser-less `extractConfigSection` helper, the sample
`assets/zigzag/system_layout_slice.yaml`/`system_settings_slice.yaml` fixtures that existed only to
feed it, and `tests/zigzag/test_system_projector.cpp`.

A system store is a slice and nothing else (2026-12-23). `initializeSystemStore()`
(`apps/common/xanadu/system_docs.cpp`) writes slice genesis and the default rows. What the retired
page said is in the slice: the purpose (and, for keymap and UI, the shape rules and reading
guidance) is the note on the home cell (`systemStorePurpose()`), and each setting's role, unit,
range and default are its own `d.notes`, `d.min`/`d.max` and `d.default` cells. The per-entry
descriptions the page repeated were stale (older defaults, settings since removed) and were not
carried over. An existing store gets every default row it lacks and the range text of the rows it
has when it is opened (`refreshSystemStore()`, all kinds but pouches, whose rows are the user's own
zones); a user's values, Notes and added rows are never rewritten, and only text of exactly the form
`; range: <min> to <max>` is the system's to replace.

______________________________________________________________________

### 6.2 Standardized 10-Dimension Cell Geometry & Store-Exclusive Loaders

All sovereign system stores (`system://keymap`, `system://settings`, `system://layout`,
`system://ui`, `system://pouches`) use a standardized 10-dimension Zigzag cell layout:

1. **`d.dims`**: Dimension registry minted by `sliceGenesis` posward from `homeCell`.
1. **`d.vars`**: Master setting names posward from `homeCell`, and member clones posward from
   group/subgroup cells.
1. **`d.values`**: Active typed setting values posward from master setting name cells.
1. **`d.groups`**: Posward from `homeCell`. The first cell is the blank empty group (`""`) for
   ungrouped settings; subsequent cells represent top-level dot-separated groups (`hud`, `physics`,
   etc.) and connect sibling groups.
1. **`d.subgroups`**: Hierarchical nested subgroup ranks posward from parent group cells (e.g. `hud`
   $\to$ `velocity`).
1. **`d.clone`**: Clones master setting names to group/subgroup member cells, and connects prototype
   type cells to expected schema type clones.
1. **`d.notes`**: Store-level description and dimension directory posward from `homeCell`, and
   human-readable setting descriptions posward from master setting cells.
1. **`d.schemas`**: Posward from setting name to a blank schema cell, and posward from the blank
   cell to the sequence of expected type clones.
1. **`d.alternates`**: Posward between blank schema cells for alternative accepted shapes (e.g. 3
   floats vs 3 ints).
1. **`d.default`**: Posward from each schema type clone to its default value cell.
1. **`d.args`**: Posward from a master setting cell, one cell per cell argument. `system://keymap`
   uses it for a binding of a routine that takes arguments (`std:ui/view` and its three axis names),
   and `input.modalGlobalCommands` uses it for one allowed command per cell, so no argument or
   command is written into a setting's name or split from its value. A keymap store without it is
   the shape before H5 and is refused by name (`KeymapShapeUnreadable`);
   `Session::systemStoreIndex()` moves it aside and writes the default. A `SettingSpec` may give its
   group path explicitly, so a leaf is taken verbatim (a `.` in it is a character, not a separator);
   user macros are members of the keymap's `macro` group.

#### Store-Exclusive Configuration Loaders

All legacy YAML parsers (`fromYaml`, `fromSlice`, `fromSystemText`, `parse*Config`) and non-store
representations have been permanently eliminated. All configuration structs in
`apps/common/xanadu/system_docs.hpp` load exclusively from sovereign `Store` instances:

```cpp
namespace xanadu {

struct LayoutConfig {
  std::uint32_t columns{2};
  float pageWidthPx{800.0F};
  float pageHeightPx{1000.0F};
  ToastAnchor toastAnchor{ToastAnchor::TopRight};
  float toastOffsetX{24.0F};
  float toastOffsetY{48.0F};
  PouchDock pouchDock{PouchDock::Right};
  float documentSpacingX{70.0F};
  bool transclusionPrisms{true};
  bool transclusionLoom{true};
  bool xanalinkRibbons{true};
  PhysicsConfig physics{};
  BeamConfig beams{};
  ZigzagPresentationConfig zigzag{};

  /// Store-exclusive loader: reads directly from 10-dimension sovereign cells
  [[nodiscard]] static LayoutConfig fromStore(const Store &store);
};

// SettingsConfig, KeymapConfig, UIConfig, and PouchConfig implement identical fromStore loaders
} // namespace xanadu
```

#### Dynamic Schema Validation & Live Reload

`SystemStoreModel::fromStore(store)` constructs an active snapshot of all settings, groups, values,
and schemas. When a user edits cells:

- Edits are validated dynamically against `entry->schema.alternatives`.
- If a schema violation occurs (e.g. string supplied where a float is expected, or missing
  elements), `updateSetting` rejects the mutation with `std::invalid_argument`.
- Subsystem hot-reload callbacks verify `SystemStoreModel::fromStore(store).isValid()` before
  applying changes, preventing invalid states from disrupting the runtime.

#### Unified C++ Setting API

The system provides type-safe, variadic, and span-based APIs for querying and mutating settings:

```cpp
using CellValue = std::variant<double, std::int64_t, bool, std::string>;

// Get active setting values
std::vector<CellValue> vals = store.getSetting("physics.kRepel");

// Update setting with dynamic schema validation
store.setSetting("physics.kRepel", 450.0);

// Reset setting to its schema default
store.resetSettingToDefault("physics.kRepel");
```

______________________________________________________________________

### 6.3 Implementation & Test Reference Map

| Component               | Source Path                                                                | Key Responsibilities                                                                                |
| :---------------------- | :------------------------------------------------------------------------- | :-------------------------------------------------------------------------------------------------- |
| **System Docs Header**  | [`apps/common/xanadu/system_docs.hpp`](apps/common/xanadu/system_docs.hpp) | 10-dimension constants, `namespace settings`, `SettingSpec`, `SystemStoreModel`, store-only configs |
| **System Docs Impl**    | [`apps/common/xanadu/system_docs.cpp`](apps/common/xanadu/system_docs.cpp) | Genesis topology, setting population, schema validation, `fromStore` loaders, C++ API               |
| **Comprehensive Tests** | [`tests/xuzz/system_docs_test.cpp`](tests/xuzz/system_docs_test.cpp)       | 10-dimension geometry, genesis topology, schema validation, store-exclusive loaders                 |

______________________________________________________________________

## 7. Integration Roadmap & Stage Alignment

The System Xanadoc paradigm seamlessly weaves through all stages of the system overhaul:

1. **Stage 1: DRY Consolidation & Spatial Foundation** *(Completed)*:
   - Consolidated YAML parsing helpers (`apps/common/yaml_helpers.hpp`).
   - Spatial quadratic Bezier evaluation template (`gleditor::spatial::evaluateQuadraticBezier`).
   - Unified hex color parsing in `gleditor::color`.
1. **Stage 2: Buffer Abstraction & Layer Promotion** *(Completed)*:
   - Introduced persistent mapped streaming buffer interface (`render::IStreamBuffer`).
   - Promoted Zigzag core structures and manifolds to `apps/common/xanadu/zigzag/`.
   - Decoupled `UnifiedTransclusionEngine` from backend-specific OpenGL buffers.
1. **Stage 3: Multidimensional System Slices & Bidirectional Bridge** *(Completed, then retired
   2026-09-17 -- see §6.1)*:
   - Created `zz_system_projector.hpp/.cpp` for bidirectional projection between 3-page stores and
     Zigzag slices.
   - Authored canonical `assets/zigzag/system_layout_slice.yaml`.
   - Added dual-stack loaders (`fromSlice` and `fromYaml`) across `LayoutConfig`, `SettingsConfig`,
     `KeymapConfig`, `UIConfig`.
   - Verified bidirectional live edit propagation in `test_system_projector.cpp`.
1. **Stage 4: Pouch Drawer & Clasp Bench**:
   - Directly backed by `system://pouches` and multidimensional drop-zone slices.
1. **Stage 5-7: Transclusion, Break Controls & Swarm Telescope**:
   - Transcluding community keymap and theme scrolls across the DHT swarm.
