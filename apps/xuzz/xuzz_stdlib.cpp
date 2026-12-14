/**
 * @file xuzz_stdlib.cpp
 * @brief The std:xuzz catalog.
 */
#include "xuzz_stdlib.hpp"

#include <array>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/xanadu/vortex/module_builder.hpp"

namespace xuzz {

namespace {

using zigzag::CellRef;
using zigzag::vortex::InstallerModuleRow;

// The module's id is the digest of the cells its builder below writes; the
// installer test recomputes it and prints the value to put here when the
// catalog changes. There is no std:xudu module: its catalog held the same
// exports as std:xuzz, which hashes the same cells (an instruction's label is
// display text the digest does not read), and one id is one module (§6.7).
// The keymap already reads every std:xudu action as its std:xuzz one.
constexpr std::array<InstallerModuleRow, 1> kXuzzModules{{
    {"std:xuzz",
     "c1b77209b801a4681a2968e57e73e22929aed1bf80ccb558679325c6495291ab"},
}};

/// One application action: its export name and its cell's label. Each is a
/// wing routine with one result cell whose run does nothing; the application
/// dispatches the action by name.
struct Action {
  std::string_view name;
  std::string_view label;
};

constexpr std::array<Action, 43> kXuzzActions{{
    {"quit", "#XUZZ_QUIT"},
    {"save", "#XUZZ_SAVE"},
    {"close", "#XUZZ_CLOSE"},
    {"next_doc", "#XUZZ_NEXT_DOC"},
    {"prev_doc", "#XUZZ_PREV_DOC"},
    {"doc_1", "#XUZZ_DOC_1"},
    {"doc_2", "#XUZZ_DOC_2"},
    {"doc_3", "#XUZZ_DOC_3"},
    {"doc_4", "#XUZZ_DOC_4"},
    {"doc_5", "#XUZZ_DOC_5"},
    {"doc_6", "#XUZZ_DOC_6"},
    {"doc_7", "#XUZZ_DOC_7"},
    {"doc_8", "#XUZZ_DOC_8"},
    {"doc_9", "#XUZZ_DOC_9"},
    {"back", "#XUZZ_BACK"},
    {"new_doc", "#XUZZ_NEW_DOC"},
    {"forward", "#XUZZ_FORWARD"},
    {"open_doc", "#XUZZ_OPEN_DOC"},
    {"close_doc", "#XUZZ_CLOSE_DOC"},
    {"onion_skin", "#XUZZ_ONION_SKIN"},
    {"pouch_toggle", "#XUZZ_POUCH_TOGGLE"},
    {"pouch_toggle_f2", "#XUZZ_POUCH_TOGGLE_F2"},
    {"telescope_toggle", "#XUZZ_TELESCOPE_TOGGLE"},
    {"telescope_toggle_f3", "#XUZZ_TELESCOPE_TOGGLE_F3"},
    {"tension_physics_toggle", "#XUZZ_TENSION_PHYSICS_TOGGLE"},
    {"unlock_transcopyright", "#XUZZ_UNLOCK_TRANSCOPYRIGHT"},
    {"unlock_transcopyright_f5", "#XUZZ_UNLOCK_TRANSCOPYRIGHT_F5"},
    {"unlock_transcopyright_ctrl_u", "#XUZZ_UNLOCK_TRANSCOPYRIGHT_CTRL_U"},
    {"scrub_forward", "#XUZZ_SCRUB_FORWARD"},
    {"scrub_backward", "#XUZZ_SCRUB_BACKWARD"},
    {"transclude", "#XUZZ_TRANSCLUDE"},
    {"xanalink", "#XUZZ_XANALINK"},
    {"cancel_link", "#XUZZ_CANCEL_LINK"},
    {"beams", "#XUZZ_BEAMS"},
    {"sworph", "#XUZZ_SWORPH"},
    {"publish", "#XUZZ_PUBLISH"},
    {"history", "#XUZZ_HISTORY"},
    {"delete", "#XUZZ_DELETE"},
    {"page_break", "#XUZZ_PAGE_BREAK"},
    {"hypertime_map", "#XUZZ_HYPERTIME_MAP"},
    {"map", "#XUZZ_MAP"},
    {"scrub_back", "#XUZZ_SCRUB_BACK"},
    {"radial_menu", "#XUZZ_RADIAL_MENU"},
}};

/// The builder of one catalog module over @p actions.
auto catalog(zigzag::vortex::VortexStdLib &stdlib,
             const std::span<const Action> actions) {
  return [&stdlib, actions](zigzag::vortex::abi::ModuleInstaller &mod) {
    auto &core = stdlib.core();
    for (const auto &action : actions) {
      const CellRef out = core.arena().makeCell();
      const CellRef op =
          stdlib.vm().mintOpcode(zigzag::vortex::OpcodeKind::Nop, action.label);
      core.bindOutput(op, out);
      stdlib.registerWingRoutine(op, {}, {out});
      if (auto added = mod.addExport(std::string{action.name}, op); !added)
        throw std::logic_error("installing " + mod.path() + ": " +
                               added.error().message);
    }
  };
}

} // namespace

std::span<const InstallerModuleRow> xuzzInstallerCatalog() {
  return kXuzzModules;
}

void installXuzzModules(zigzag::vortex::VortexStdLib &stdlib) {
  zigzag::vortex::abi::installModule(stdlib, kXuzzModules[0],
                                     catalog(stdlib, kXuzzActions));
}

} // namespace xuzz
