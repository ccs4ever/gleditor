#ifndef COMMON_XANADU_VORTEX_FUNCTION_VALUE_HPP
#define COMMON_XANADU_VORTEX_FUNCTION_VALUE_HPP

/**
 * @file function_value.hpp
 * @brief A function as a value one language passes to another.
 *
 * Every language hands one over in one form: a closure applied under
 * ClosureCallMode::Explicit, with a stream of values for each argument, that
 * answers a stream (or a cell) of every answer. So the language that receives
 * one applies it and never asks who made it. Code that answers by backtracking
 * is collected inside the call, which undoes what it changed; that is also
 * what makes it sound to call back into code that is still waiting (module
 * ABI, extensions §9.3).
 *
 * Such a value names cells of the run that made it, and goes with them.
 */

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vortex/routine_assembler.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include <gleditor/cpp26.hpp>

namespace zigzag::vortex::abi {

/// A function a program can pass on: CreateClosure over @p descriptor, with a
/// stream of one value for each capture, makes the value.
struct FunctionForm {
  /// The closure descriptor.
  CellRef descriptor{noCell};
  std::size_t arity{0};
  /// Its instructions, for the module that holds it.
  std::vector<CellRef> instructions;
  /// In a module build, the cell its linked call names the export by, for
  /// addLinkSite with @p id and @p key.
  std::optional<CellRef> holder;
  ModuleId id;
  ExportKey key;
};

/// The type of a function whose signature is @p signature.
[[nodiscard]] SignatureType functionType(const Signature &signature);

/// The import of @p request as a function a program passes on. The signature
/// the import writes types it, else @p expected, the Function type of the
/// parameter it goes to, else the one the export publishes; without any, it
/// takes and answers any values. The refusal says why the export does not fit.
[[nodiscard]] Result<FunctionForm>
importedFunction(VortexCore &core, VortexVM &vm, CalleeRequest request,
                 const SignatureType *expected);

/// Emits code that answers by backtracking: @p captured and @p arguments name
/// the cells it is called with, and at each solution the run goes on after it
/// with the answer in the register it returns.
using SolutionBody = gleditor::cpp26::function_ref<CellRef(
    RoutineAssembler &as, std::span<const CellRef> captured,
    std::span<const CellRef> arguments)>;

/// A function of @p arity arguments, made with @p captures values, over
/// @p body: called for each combination of its arguments' values, the last
/// one's varying fastest, it answers every solution in order.
[[nodiscard]] Result<FunctionForm>
solutionFunction(VortexCore &core, VortexVM &vm, std::string_view name,
                 std::size_t captures, std::size_t arity, SolutionBody body);

} // namespace zigzag::vortex::abi

#endif // COMMON_XANADU_VORTEX_FUNCTION_VALUE_HPP
