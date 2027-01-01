/**
 * @file result_text.hpp
 * @brief How a query result's value reads to a person, for every CellValue
 *        alternative the host can receive.
 */
#ifndef COMMON_XANADU_VORTEX_RESULT_TEXT_HPP
#define COMMON_XANADU_VORTEX_RESULT_TEXT_HPP

#include <optional>
#include <string>
#include <string_view>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {

/// A cell the result names, spelled as the other front ends spell one
/// ("#12"). It is an address for reading, never a value to compute with: the
/// reference itself is what promote and export relocate.
[[nodiscard]] std::string referenceText(const CellReference &reference);

/// The result value as a person reads it: text as itself, a number or boolean
/// by its shortest round-trip spelling, a reference by referenceText.
[[nodiscard]] std::string resultText(const CellValue &value);

/// The logic term @p term with its bindings, as Prolog writes one: `f(X, [a])`.
/// Absence means an invalid term or child reference. A lazy value already
/// evaluated reads as its value, and one that is not as `_lazy`; a reference
/// to any other cell names that cell. Never runs anything.
[[nodiscard]] std::optional<std::string> termText(VortexCore &core,
                                                  CellRef term);

/// The cell termText() writes for @p cell: through its bindings, a view and a
/// lazy value already evaluated. nullopt for an invalid reference.
/// @p logic is the core's.
[[nodiscard]] std::optional<CellRef>
termCell(const VortexCore &core, const zigzag::Vlog &logic, CellRef cell);

/// Whether @p cell, one that termCell() answers, is a lazy value that is not
/// evaluated.
[[nodiscard]] bool isUnevaluated(const VortexCore &core, CellRef cell);

/// What stands for such a value.
inline constexpr std::string_view lazyText = "_lazy";

/// termText() of what @p cell stands for when that is a term with arguments, so
/// a language with no terms of its own still writes one it was answered;
/// nothing for any other cell.
[[nodiscard]] std::optional<std::string> compoundText(VortexCore &core,
                                                      CellRef cell);

/// The value @p cell holds: a term with arguments or an unbound variable by
/// termText, also where the cell holds the term by a reference, and any other
/// value by resultText. A lazy value reads as it does in a term.
[[nodiscard]] std::string heldText(VortexCore &core, CellRef cell);

/// The arguments of a request of the output service (kOutputService) as the
/// one text it asks to print: each by heldText, in order.
[[nodiscard]] std::string hostText(const HostRequest &request);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_RESULT_TEXT_HPP
