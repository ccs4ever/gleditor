# Slice detail: landing on a cell shows what it holds, and the empty space shows more cells

Status: **proposal, 2026-12-24, awaiting approval** (card SLICEDETAIL). Nothing here is built.
Method: every claim cites `path:line` at `slicedetail` tip `12014ae9`. Counts are from the real
registry opened into a scratch profile (never the owner's). Costs marked _measured_ were timed on
this tree; costs marked _estimate_ were not. The mock-ups were drawn by a throwaway script from the
real settings and keymap rows with the current look; they are pictures of intent, not screenshots of
code. They are in `design/mockups/slice-detail/` and named in each option.

## 0. Rulings this note works inside

- **R1.** System stores are ZigZag slices only: no separate page, list or panel
  (`apps/xuzz/xuzz_app.cpp` `showSliceOf`; SYSTEMSLICE, SLICEVIEW).
- **R2.** User Notes are never rewritten. The system owns only the text `; range: <min> to <max>`
  inside a note (`apps/common/xanadu/system_docs.cpp:2118-2140`); every other character is the
  user's.
- **R3.** A new action gets a default chord in `system://keymap` in the same change.
- **R4.** Changes to `libgleditor` stay generic. A VM, stdlib or on-disk change is its own approval.

## 1. What a user meets today

The real registry: **467 settings in 21 top-level groups** (111 group paths; the largest,
`vagent.epistemic`, has 61 members) and **188 keymap rows** (187 in one ungrouped rank, one under
`input`). 437 settings carry integer or real bounds. A note is up to 319 characters.

Landing on a setting shows its name card and three neighbours.

- **Three, because the radius is fixed.** `mapAxis` walks at most `scene_.neighborhood_radius` cells
  each way along each of three axes (`zigzag_visualizer.cpp:1495-1535`), and the default is 3
  (`zzstructure.hpp:187`). At 96 px a card, the 700 px of clear height at 1400x900 holds about 7
  cards, so 3 each way nearly fills it, but at 40 px (the base's compact rows) it holds 16 and the
  width beside a rank is empty whatever the pitch (`sv/final/settings.png`).
- **No value, no Notes.** `d.values`, `d.notes` and `d.schemas` are not on the open axes (d.groups,
  d.vars). Reaching them means `:view d.clone d.values d.notes`, a typed command
  (`zigzag_visualizer.cpp:4062-4090`), then `Left`, `Up`, `PageUp`. The SLICEVIEW walk took ten key
  presses and one typed command.
- **Editing is unguarded.** `E` edits the focused cell (`zigzag_commands.cpp:211`; default in
  `system_docs.cpp:1558`). `updateFocusCellText` redirects a clone to its master
  (`zigzag_visualizer.cpp:703-711`) and writes with `engine_->updateCellText`, with no schema check.
  The schema check exists: `SystemStoreModel::validate` (`system_docs.hpp:1044`,
  `system_docs.cpp:3130`) is what `updateEntry` calls and throws on (`system_docs.cpp:3163-3171`).
  The slice edit path never calls it, so an out-of-range value is accepted and refused later by its
  consumer (`system_docs.hpp:1041-1043`). The user sees nothing.
- **No find.** `/` is a Vortex path (`navigateVQL`, `zigzag_visualizer.cpp:3920`). Reaching row 93
  of 187 is 92 presses of `Up`. `Ctrl+Home`/`Ctrl+End` hop along X only
  (`zigzag_commands.cpp:184-187`).

## 2. The goals, as tests

- **G1.** Landing on a setting shows its value and Notes beside it with no typed command.
- **G2.** Editing the value from there is obvious and shows the range and any refusal.
- **G3.** The empty space shows more cells: several hundred settings can be scanned and one found by
  group and by name.
- **G4.** It stays an ordinary slice, and the rule helps any slice.

G3 does not depend on how detail is shown, so it is one **base** (§3) that every option includes and
prices once. The options (§4) differ only in G1, G2 and G4.

## 3. The base: fill the clear area, and find

`SLICEVIEW` item A2 gave the slice a clear area: the window less the chrome along its edges and the
minimap (`zigzag_visualizer.cpp` `clearArea_`, `clearOfChrome` at `:1826`). The base spends it.

1. **Radius from the area.** Each axis walks as many cells as fit in `clearArea_` at the card pitch,
   up to a ceiling, instead of 3. On its own this changes little at 1400x900 (see §1); with item 2
   and on a large window it is what fills the area. `bridge.cellRadius` (`system_docs.cpp:549`)
   stays what the bridge reads. New rows: `zigzag.rankRadiusMax` (integer, default 60, min 3) is the
   ceiling, so a 20,000-cell rank is still a bounded walk.
1. **Compact rows in a dense rank.** When more than `zigzag.compactRowMinCells` (default 12) cells
   of one rank would be drawn, their cards are one line high and drop the `#id` caption, except the
   focused card (SLICEVIEW item 2 made the label primary at every size, so the text stays). Pitch
   falls from about 96 px to 40, giving 16 rows at 1400x900 and 8 at 640x600 (`base_1400.png`,
   `base_640.png`).
1. **Find by name, new action `zigzag.find`, default `Ctrl+F`.** Opens a one-line find bar (the
   command bar's text path, `zigzag_visualizer.cpp:4046`, reused for input). Typing narrows to the
   cells whose first label line contains the text, case-folded; the master's dotted name counts, so
   `vortex.call` finds the whole group. `Enter` moves focus to the next match, `Shift+Enter` the
   previous (new actions `zigzag.find_next`/`zigzag.find_prev` default `Ctrl+G`/`Ctrl+Shift+G` while
   the bar is closed), `Escape` closes and keeps the focus. The bar says "3 matches".
1. **Out to the group, new action `zigzag.hop_head_y`, default `Ctrl+Up`** (and `hop_tail_y`,
   `Ctrl+Down`): the Y twin of the X hops at `zigzag_commands.cpp:184-187`. From a member it reaches
   the group cell, from which `Right` is the next group. "By group" is `Ctrl+Up`, `Right`, `Up`.

Cost per frame, _measured_ (a throwaway `drawFrame` test on the real settings store, recording
device, focus moved every frame to force the rebuild, 100 frames): 0.19 ms at radius 3, 0.29 at 12,
0.35 at 40 and 0.38 at 150, against the 5.2 ms whole-frame median that software GL spends
(`sv/after/bench.txt`). Off-screen cards are culled by `outsideFrustum` before any quad is built
(`zigzag_visualizer.cpp:2230`). A static frame does not rebuild at all. Find is a linear read of a
cell's text: about 4,300 cells in the settings store, _estimated_ at 1 to 2 ms per keystroke, which
a keystroke budget carries; if a measurement says otherwise the matches can be indexed when the head
changes.

What the base cannot do: find only reads the cells of this slice (not other stores); several hundred
cells are **scanned** by eye in a column of 16, so a 187-row rank is twelve screens, and that is why
find and the group hop exist.

## 4. Options for G1, G2 and G4

All three are shown on `fontSize` (ungrouped; value 16; note "Base text point size"), the scenario
"find `fontSize`, read its Notes, change it". Presses are from a slice that already has the
keyboard. `Alt+` chords are only needed for the first key after open, as in SLICEVIEW.

### Option A: attached cards (recommended)

**Rule.** The focused cell's links along dimensions that are not on an axis are drawn as dashed
**attached cards** beside it, each captioned with its dimension, at most `zigzag.attachedMax`
(default 4, min 1) and `+n` for the rest. Nothing changes on the axes, so the user's view, siblings
and orientation stay put. A cell with no off-axis links shows no attachments.

**Sees and presses** (`optionA_1400.png`, `optionA_640.png`).

1. `Ctrl+F`, type `fontSize`, `Enter`. Focus lands on `fontSize` #44; the focus bar reads
   `Focus: fontSize #44 [clone of #42] value 16` with
   `Attached: d.values, d.notes, d.clone [A cycles]` on the right. Four more `fontSize` rows exist
   under the `ui.font` groups, so `Enter` again walks to them; "5 matches" says so.
1. The value (large, `16`, `float, no range`, `[E] edit`) and Notes (`Base text point size`) are
   already on screen to the right. No command was typed apart from the search.
1. `E`. The focused cell is a setting, so `E` edits its value in the attached value card, not its
   name (a system store's names are the registry's). The card becomes an edit box with the text
   selected.
1. Type `18`, `Return`. The edit goes through `SystemStoreModel::updateSetting`
   (`system_docs.cpp:3142-3153`) so `validate` runs. Accepted: the card shows `18`, the HUD says
   `saved`. Refused, for example `999` against a bound of 6 to 72: the editor stays open, the card
   border turns red and it reads `refused: 999 is above the maximum 72 (range 6 to 72)`; `Escape`
   drops the edit. The range shown is the schema's bounds (`d.min`/`d.max`, `system_docs.cpp:2049`
   and the `SettingSchemaShape` bounds at `:827-834`), not the user's note text.
1. Notes are the user's: `A` moves focus to the Notes card, `E` edits it as plain text with no
   validation and the system's `; range:` tail kept verbatim (R2).

**Keymap binding** (`base_1400.png` shows the find, `optionA` shows the same cards for a row):
`Ctrl+F` `mark`, `Enter` to `std:zigzag/mark_cell` (row 93 of 187); the value card says `M` and the
note `Key to mark the focused cell as the far end of a link`; `E`, `N`, `Return` rebinds it. A
duplicate chord is refused with the same red line: the keymap loader already knows when two actions
share a key and logs it (`xuzz.keymap` warning "only std:xuzz/publish can run"), and A turns that
into the refusal text.

**Screen reader.** The focused list item keeps today's name and gains the value:
`fontSize (#44) [clone of #42] [links along d.vars, d.clone] (Focused)` with the node's value `16`
(`zigzag_visualizer.cpp:2830-2863` builds the name; `node.value` is where the value goes). Attached
cards are child nodes: `value`, value `16`, description `float, no range`; `Notes`, value the full
text. The visible captions are their names (SLICEVIEW rule). `A` and `E` move and announce like any
focus move; an edit refusal is announced as an alert with the same sentence it draws.

**Ordinary slices.** Any cell with links off the axes shows them; nothing else changes. In
`slice_then_xanadoc` the home cell would show its `.defaultd.` link. In a dense slice it could add
noise, so `zigzag.attachedMax` bounds it and `+n` says there is more; a row `zigzag.attachedCards`
(bool, default true) turns the whole rule off.

**640 px** (`optionA_640.png`). Two attached cards at most (the rest `+n`), the value card first;
the Notes card clips to `zigzag.cardLabelMaxLines` (3) lines with an ellipsis and `A` then `E` or
the screen reader reads the rest. Cards are placed by the same clear-area test as every card, so
none lands under the tab bar, hint bar or minimap. **Several hundred cells:** unchanged; attachment
is of the focused cell only.

**Cost.** Per focus change: `manifold.dimensionsOf(focus)` (at most the store's dimensions, 12 in
settings), one `linked` read per off-axis dimension, one text shaping per attached card (cached by
the shaping cache). _Estimate_ 0.05 ms for a 300-character note. Per static frame: zero.

**Reuses.** `mapNeighbor` placement and `cellLayout` (`zigzag_visualizer.cpp` rank mapping and
layout cache), `focusDimensionNames` (`:1266`) for the dimension list, `alongLabel`
(`hud_layout.hpp:71`), `SystemStoreModel::validate`/`updateSetting`, `clearOfChrome`, the command
bar's text-entry path. **New:** actions `zigzag.cycle_attached` (`A`/`Shift+A`, both free in
`system_docs.cpp` defaults), `zigzag.find` family, `zigzag.hop_head_y`/`tail_y`; rows
`zigzag.attachedMax`, `zigzag.attachedCards`, `zigzag.rankRadiusMax`, `zigzag.compactRowMinCells`.

**Cannot do.** Show the value of every row at once: a column of values beside 16 rows is a table,
which attached cards are not (§5 refuses that for now). Edit a value of a store that has no schema
beyond plain text; those edit as text exactly as today.

### Option B: the view follows the focus into the master

**Rule.** When focus lands on a clone, rebind the axes around its master (X d.clone, Y d.values, Z
d.notes): the focus-time version of `fitViewToHome` (`zigzag_visualizer.cpp:314`) with
`homeAxisCandidates` run on the focused cell (`view_axes.cpp`).

**Sees and presses** (`optionB_1400.png`, `optionB_640.png`). `Ctrl+F fontSize Enter`: the view
changes under the user: master #42 centred, clone #44 (focus) to its right, `16` above, Notes drawn
in Z under the master. `Up` to the value, `E`, `18`, `Return`. Notes: `PageUp`. The group's siblings
are no longer on screen, so to find the next setting `Shift+Tab` must restore the previous axes.
Range and refusal: the same `validate` hook as A, drawn on the value card.

**Screen reader.** The view change is announced with the dimension list each time focus crosses a
clone/master boundary ("links along d.clone, d.values, d.notes"), which is chatty during a scan. The
value and Notes are cells in the ordinary list; no new nodes.

**Ordinary slices.** It is a rule on any focus: the axes follow whatever the focused cell leads
along. In a plain document slice that moves the axes at each step. That is the objection:
`viewPicked_` exists so a user's view is never replaced (SLICEVIEW item 1), and a rule that replaces
it on every move is the opposite.

**640 px.** Z cards sit on the master (`optionB_640.png` has to shift the note aside). **Several
hundred cells:** scanning needs the group rank, which the rebind removes.

**Cost.** Per focus change: `homeAxisCandidates` bounded at `zigzag.axisProbeCells` (1024) cells per
dimension, 12 dimensions: up to about 12,000 link reads, _estimate_ 0.3 to 0.6 ms, on every step.
**Reuses** the SLICEVIEW axis code entire. **New:** one action to restore the last view.

**Cannot do.** Keep siblings and detail on screen together; keep a user's view.

### Option C: bundles the store's schema suggests

**Rule.** The store declares, per kind of cell, which axes show it best (settings: X d.values, Y
d.vars, Z d.notes); landing on a cell of that kind opens that bundle. It is `DimensionBundle`
(`zzstructure.hpp:111-118`) with the bundle named by data instead of a hard-coded enum.

**Sees and presses** (`optionC_1400.png`, `optionC_640.png`). `Ctrl+F fontSize Enter` lands on the
master #42 with siblings still up the Y rank, its value one `Right` away, Notes on Z. `Right`, `E`,
`18`, `Return`; Notes `PageUp`. Range and refusal: as B.

**Screen reader.** Ordinary list items; no new nodes.

**Ordinary slices.** Only stores that declare a bundle change; every other slice is untouched. So
the rule does not help "any slice" (G4), and every language store would have to declare one.

**640 px.** Z note overlaps the group card as in `optionC_640.png` unless drawn aside. **Several
hundred cells:** as the base.

**Cost.** One read per bind of the declaring cell; zero per frame. **Needs an on-disk change**: a
new dimension (for example `d.views`) in the store, written by `initializeSystemStoreGenesis`
(`system_docs.cpp:1996-2052` mints today's twelve) and a version bump. That is R4: its own approval,
VM-free but format-visible, and old stores would be rewritten. **New:** the dimension, its reader,
the schema vocabulary.

**Cannot do.** Anything for a store with no declaration; show detail without a hop to it (`Right`),
so G1 "beside it" is one step short.

## 5. Recommendation and refusals

**Recommend A with the base.** It is the only option that meets G1 to G4 together and changes no
user view, no format and no VM: detail appears beside the focus, siblings and the group rank stay,
the rule is "show what the focused cell links along that you are not already looking at", which
helps any slice, and the pieces it needs (`validate`, `dimensionsOf`, the layout cache, the clear
area) already exist. Its price is two new settings-dependent behaviours (attached cards and an edit
hook) and five actions with default chords, all bounded by rows.

**Refused, with the price that decided it.**

- **B, follow into the master.** It re-binds the user's axes on every clone, so it cannot keep the
  group rank and the detail in view together, it makes a screen reader repeat the view change, and
  it costs a bounded probe per step; the same job is done by A at no view change.
- **C, declared bundles.** It needs an on-disk dimension and a format bump to put in data what the
  focused cell's own links already say, helps only stores that declare, and still takes a hop to
  reach the value. It may return later as a hint that only orders and captions A's attachments, a
  separate approval.
- **Rank grid / wrapping** (not drawn): lay each group's members in a column beside the others so
  hundreds of rows fit a screen. It makes stepping follow what is seen rather than what is linked
  (`Up` at a column's end would continue in the next), which breaks the ZigZag rule that position is
  the link, and it hides the group rank as a rank. The base's compact rows, find and group hop reach
  the same rows with every key still meaning one link.
- **A separate list, panel or page for settings.** R1.
- **Autosize the card to its note.** Notes reach 319 characters; the clip at three lines plus
  `A`/`E` reads them without taking the area.

## 6. Open questions for the owner

1. **`E` on a setting edits its value** (the name is the registry's). Approve, or keep `E` on the
   cell and use `A` then `E` for the value?
1. **Edit hook scope.** Route every edit of a store that has a schema through `updateSetting`
   (system stores today), or only `system://settings` and `system://keymap`?
1. **Duplicate chord** in `system://keymap`: refuse at edit (the card says so), or accept and warn
   as the loader does now?
1. **Find scope**: names only (cells on d.vars and their dotted master names), or every cell's first
   line? Names only is a smaller, quieter result list; the cost above assumes every cell.

## 7. Cards if approved

- **D0** Base: area radius, compact rows, the four rows' keymap and settings entries, tests at 480,
  640, 800 and 1400 px. **D1** find and the Y hops. **D2** attached cards and `A`. **D3** the value
  edit hook, range text and refusal, announced and drawn. **D4** accessibility nodes and names. Each
  is a commit with its tests; none touches the VM, stdlib or the on-disk formats.
