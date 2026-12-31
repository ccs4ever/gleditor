/**
 * @file vortex_stdlib_ui.cpp
 * @brief The std:ui, std:nav-actions, std:bridge and std:zigzag-actions
 *        catalogs.
 */
#include "common/ui/vortex_stdlib_ui.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/module_builder.hpp"

namespace zigzag::vortex {

namespace {

// Each module's id is the digest of the cells its builder below writes; the
// installer test recomputes it and prints the value to put here when a
// builder changes.
constexpr std::array<InstallerModuleRow, 4> kUiModules{{
    {"std:ui",
     "b97a26fb880af5877863def6e27834d8b893e2d1058fcc0b24cdea307369f368"},
    {"std:nav-actions",
     "f35064deca5597320d7d9e6131d8f8eb831d36d8ef1b11db5e4fe104486573d4"},
    {"std:bridge",
     "a5ff4ed4ebe1151c7c48b4cf318c93ee591412a185f18a53049f16c055619b93"},
    {"std:zigzag-actions",
     "92b77ac8b270a0281e754f9c57602e401cd1a8f90e3bfe7a7c4c1185d8fc54d9"},
}};

/// One host routine: its export name, its cell's label, and how many input
/// cells it takes (each writes one result cell).
struct HostAction {
  std::string_view name;
  std::string_view label;
  std::size_t inputs{0};
};

constexpr std::array<HostAction, 38> kUiActions{{
    {"view", "#UI_VIEW", 3},
    {"swap_axes", "#UI_SWAP_AXES"},
    {"cycle_dims_forward", "#UI_CYCLE_DIMS_FORWARD"},
    {"cycle_dims_backward", "#UI_CYCLE_DIMS_BACKWARD"},
    {"bundle_execution", "#UI_BUNDLE_EXECUTION"},
    {"bundle_scope", "#UI_BUNDLE_SCOPE"},
    {"bundle_contract", "#UI_BUNDLE_CONTRACT"},
    {"bundle_logic", "#UI_BUNDLE_LOGIC"},
    {"bundle_stdlib", "#UI_BUNDLE_STDLIB"},
    {"bundle_cycle", "#UI_BUNDLE_CYCLE"},
    {"swap_xy", "#UI_SWAP_XY"},
    {"toggle_palette", "#UI_TOGGLE_PALETTE"},
    {"vql_translate_attach", "#UI_VQL_TRANSLATE_ATTACH"},
    {"toggle_command_bar", "#UI_TOGGLE_COMMAND_BAR"},
    {"open_command_bar_slash", "#UI_OPEN_COMMAND_BAR_SLASH"},
    {"open_command_bar_colon", "#UI_OPEN_COMMAND_BAR_COLON"},
    {"confirm_action", "#UI_CONFIRM_ACTION"},
    {"dismiss_overlay", "#UI_DISMISS_OVERLAY"},
    {"view_mode_content_1", "#UI_VIEW_MODE_CONTENT_1"},
    {"view_mode_content_v", "#UI_VIEW_MODE_CONTENT_V"},
    {"view_mode_topology", "#UI_VIEW_MODE_TOPOLOGY"},
    {"view_mode_topology_t", "#UI_VIEW_MODE_TOPOLOGY_T"},
    {"zigzag_toggle_palette", "#UI_ZZ_TOGGLE_PALETTE"},
    {"zigzag_vql_translate_attach", "#UI_ZZ_VQL_TRANSLATE_ATTACH"},
    {"zigzag_toggle_command_bar", "#UI_ZZ_TOGGLE_COMMAND_BAR"},
    {"zigzag_open_command_bar_slash", "#UI_ZZ_OPEN_COMMAND_BAR_SLASH"},
    {"zigzag_open_command_bar_colon", "#UI_ZZ_OPEN_COMMAND_BAR_COLON"},
    {"zigzag_view_mode_content", "#UI_ZZ_VIEW_MODE_CONTENT"},
    {"zigzag_view_mode_topology", "#UI_ZZ_VIEW_MODE_TOPOLOGY"},
    {"zigzag_bundle_execution", "#UI_ZZ_BUNDLE_EXECUTION"},
    {"zigzag_bundle_scope", "#UI_ZZ_BUNDLE_SCOPE"},
    {"zigzag_bundle_contract", "#UI_ZZ_BUNDLE_CONTRACT"},
    {"zigzag_bundle_logic", "#UI_ZZ_BUNDLE_LOGIC"},
    {"zigzag_bundle_stdlib", "#UI_ZZ_BUNDLE_STDLIB"},
    {"zigzag_bundle_cycle", "#UI_ZZ_BUNDLE_CYCLE"},
    {"zigzag_swap_xy", "#UI_ZZ_SWAP_XY"},
    {"zigzag_cycle_dims_forward", "#UI_ZZ_CYCLE_DIMS_FORWARD"},
    {"zigzag_cycle_dims_backward", "#UI_ZZ_CYCLE_DIMS_BACKWARD"},
}};

// The keymap's step actions, which the host dispatches by name; std:nav keeps
// its three native routines (hop_head, hop_tail, jump_home).
constexpr std::array<HostAction, 15> kNavActions{{
    {"step_x_pos", "#NAV_STEP_X_POS"},
    {"step_x_neg", "#NAV_STEP_X_NEG"},
    {"step_y_pos", "#NAV_STEP_Y_POS"},
    {"step_y_neg", "#NAV_STEP_Y_NEG"},
    {"step_z_pos", "#NAV_STEP_Z_POS"},
    {"step_z_neg", "#NAV_STEP_Z_NEG"},
    {"zigzag_jump_home", "#NAV_ZZ_JUMP_HOME"},
    {"zigzag_hop_head", "#NAV_ZZ_HOP_HEAD"},
    {"zigzag_hop_tail", "#NAV_ZZ_HOP_TAIL"},
    {"zigzag_step_x_pos", "#NAV_ZZ_STEP_X_POS"},
    {"zigzag_step_x_neg", "#NAV_ZZ_STEP_X_NEG"},
    {"zigzag_step_y_pos", "#NAV_ZZ_STEP_Y_POS"},
    {"zigzag_step_y_neg", "#NAV_ZZ_STEP_Y_NEG"},
    {"zigzag_step_z_pos", "#NAV_ZZ_STEP_Z_POS"},
    {"zigzag_step_z_neg", "#NAV_ZZ_STEP_Z_NEG"},
}};

// The keymap's cell actions, which the host dispatches by name; std:zigzag
// keeps its native cell routines (step, insert, unlink, ...).
constexpr std::array<HostAction, 13> kZigzagActions{{
    {"rasterize_print", "#ZZ_RASTERIZE_PRINT"},
    {"export_link_package", "#ZZ_EXPORT_LINK_PACKAGE"},
    {"insert_cell_x_pos", "#ZZ_INSERT_CELL_X_POS"},
    {"insert_cell_x_neg", "#ZZ_INSERT_CELL_X_NEG"},
    {"insert_cell_y_pos", "#ZZ_INSERT_CELL_Y_POS"},
    {"insert_cell_y_neg", "#ZZ_INSERT_CELL_Y_NEG"},
    {"unlink_x_pos", "#ZZ_UNLINK_X_POS"},
    {"unlink_x_neg", "#ZZ_UNLINK_X_NEG"},
    {"delete_focus_cell", "#ZZ_DELETE_FOCUS_CELL"},
    {"delete_focus_cell_bksp", "#ZZ_DELETE_FOCUS_CELL_BKSP"},
    {"save_store", "#ZZ_SAVE_STORE"},
    {"zigzag_duplicate_cell", "#ZZ_ZZ_DUPLICATE_CELL"},
    {"zigzag_save_store", "#ZZ_ZZ_SAVE_STORE"},
}};

constexpr std::array<HostAction, 6> kBridgeActions{{
    {"doc_text", "#BRIDGE_DOC_TEXT"},
    {"store_version", "#BRIDGE_STORE_VERSION"},
    {"cell_to_doc", "#BRIDGE_CELL_TO_DOC", 2},
    {"doc_to_cell", "#BRIDGE_DOC_TO_CELL", 2},
    {"cell_royalty", "#BRIDGE_CELL_ROYALTY", 1},
    {"cell_unlock", "#BRIDGE_CELL_UNLOCK", 1},
}};

/// Mints @p action's routine cell with its parameter cells, registers it with
/// @p stdlib, and exports it from @p mod. An acknowledging action is a host
/// routine; any other is a wing routine whose run does nothing.
void addAction(VortexStdLib &stdlib, abi::ModuleInstaller &mod,
               const HostAction &action, const bool acknowledge) {
  auto &core = stdlib.core();
  std::vector<CellRef> inputs;
  for (std::size_t i = 0; i < action.inputs; ++i)
    inputs.push_back(core.arena().makeCell());
  const CellRef out = core.arena().makeCell();
  const CellRef op =
      acknowledge ? stdlib.mintAcknowledgement(action.label)
                  : stdlib.vm().mintOpcode(OpcodeKind::Nop, action.label);
  for (const CellRef in : inputs) core.bindInput(op, in);
  core.bindOutput(op, out);
  stdlib.registerWingRoutine(op, std::move(inputs), {out});
  if (auto added = mod.addExport(std::string{action.name}, op); !added)
    throw std::logic_error("installing " + mod.path() + ": " +
                           added.error().message);
}

} // namespace

std::span<const InstallerModuleRow> uiInstallerCatalog() { return kUiModules; }

void installUiModules(VortexStdLib &stdlib) {
  const auto actions = [&](const std::span<const HostAction> list,
                           const bool acknowledge) {
    return [&stdlib, list, acknowledge](abi::ModuleInstaller &mod) {
      for (const auto &action : list)
        addAction(stdlib, mod, action, acknowledge);
    };
  };
  abi::installModule(stdlib, kUiModules[0], actions(kUiActions, true));
  abi::installModule(stdlib, kUiModules[1], actions(kNavActions, false));
  abi::installModule(stdlib, kUiModules[2], actions(kBridgeActions, true));
  abi::installModule(stdlib, kUiModules[3], actions(kZigzagActions, false));
}

} // namespace zigzag::vortex
