/**
 * @file module_template.hpp
 * @brief Inline templates (`ext.inline-templates`, OAF-19;
 *        vortex-vql-scalar-extraction.md §3, §4): what a template's graph is,
 *        the checks `verify` and the expander both make of it, and the rules a
 *        template's descriptor must meet.
 *
 * A template is a `Routine` export whose convention is
 * `CallConvention::InlineTemplate`. Its definition is a `Nop` head that has no
 * effect and carries the slots, as a wing-bound routine's entry carries its
 * parameters (§9.1 form B): the head's input wing lists the formal slots in
 * the order of the descriptor's parameters, and its output wing lists the
 * result slots. The head's `+d.spin` chain is the body, in layout order, and
 * ends in a `Nop` join so that every exit `Jump` names a cell. The head is
 * never cloned.
 *
 * Producer-internal: names CellRef, so module_abi.hpp does not include it. The
 * logic lives here and in module_template.cpp; module_runtime.cpp makes one
 * call (verifyInlineTemplates) and module_descriptor.cpp one
 * (templateDescriptorFault).
 */
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {
class VortexVM;
}

namespace zigzag::vortex::abi {

/// The extension id of the machinery. A module holding either enumerator
/// requires it; a host enables it with Runtime::enableExtension.
inline constexpr std::string_view kInlineTemplatesExtension =
    "ext.inline-templates";

/// One instruction of a template body, read once.
struct TemplateOp {
  CellRef cell{noCell};
  OpcodeKind kind{};
  std::vector<CellRef> inputs;  ///< the operand cells, wing order
  std::vector<CellRef> outputs; ///< the operand cells, wing order
  /// Index in the body of the instruction a Jump or Branch goes to.
  std::optional<std::size_t> target;
};

/// A validated template graph. Nothing is minted to read one.
struct TemplateGraph {
  CellRef head{noCell};
  std::vector<TemplateOp> body; ///< layout order; the last is the Nop join
  std::vector<CellRef> formals; ///< the head's input operands
  std::vector<CellRef> results; ///< the head's output operands
  /// Cells the body writes that are neither a formal nor a result: each
  /// expansion gets fresh ones.
  std::vector<CellRef> privateSlots;
  /// Cells the body only reads that hold a scalar or text: each expansion
  /// gets a copy.
  std::vector<CellRef> constants;
};

/// Reads the template whose head is @p head and checks it (extraction §3): the
/// head is a Nop with distinct slots; every body op passes the legality
/// predicate of opcode_table.hpp and has an accepted operand count, no
/// conditions and no pipelines; the last op is a Nop; every control target is
/// a later cell of the body; every operand is a formal, a slot the template
/// writes, or a constant, and no formal is written; and every path that does
/// not refuse writes each result slot exactly once. A refusal is
/// Malformed{MalformedDescriptor} naming @p name and, for an illegal op, the
/// op, its mnemonic and the failing conjunct. Used by verify and by the
/// expander, so a template that expands is one that verifies.
[[nodiscard]] Result<TemplateGraph>
readTemplate(const VortexVM &vm, CellRef head, std::string_view name);

/// What an export's routine descriptor must look like, given its kind, when it
/// names InlineTemplate or Slot: a template is a Routine with only Required
/// Slot parameters, ExactlyOne Slot results, no default, capture or yield and
/// refused named actuals, and no other routine names Slot. The reason, or
/// nullopt. The builder and verify ask the one function.
[[nodiscard]] std::optional<std::string>
templateDescriptorFault(SymbolKind kind, const RoutineDescriptor &routine);

/// Whether @p routine holds either enumerator the extension appended.
[[nodiscard]] bool namesTemplateEnumerator(const RoutineDescriptor &routine);

/// verify's checks over every template @p info ships (§3): a module that names
/// an enumerator of the extension lists it as required; each template's
/// descriptor has the shape above; and its graph is readTemplate's. @p module
/// is the module cell whose symbol rank @p info was read from.
[[nodiscard]] std::optional<Fault>
verifyInlineTemplates(const VortexVM &vm, CellRef module,
                      const ModuleInfo &info);

} // namespace zigzag::vortex::abi
