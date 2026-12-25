#pragma once
/**
 * @file signed_call.hpp
 * @brief A call of another module's export under a signature the import
 *        wrote (vortex-module-abi-extensions.md §9.3), as one frame that a
 *        compiler of any language calls as it calls its own.
 *
 * The frame takes one stream for each argument, the values the call passes,
 * and answers one stream. It makes of them what the signature says: a call
 * for each value of a one-value argument, one list of the values of a `[T]`,
 * the values of a list for a `T*`; one answer, at most one, each of several,
 * or all of them as one list. A value of another type stops the run with a
 * message that names the export, the argument and the type.
 *
 * It is code of the importing module, so the shapes are made once here and no
 * compiler makes them itself.
 */

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {
class VortexVM;
}

namespace zigzag::vortex::abi {

/// Which of an export's answers a call takes, and what becomes of the state
/// the export changed. It concerns code that runs from an instance's image;
/// a frame returns once with every answer, and undoes nothing.
enum class AnswerMode : std::uint8_t {
  /// One at a time, the next when the caller backtracks into the call.
  Each,
  /// All of them; what the export changed is undone.
  Collect,
  /// As Collect where the signature has several answers. Where it has one or
  /// at most one, the first, and what the export changed stays.
  Keep,
};

/// The export a signed call enters, and how.
struct SignedCallee {
  ResolvedLink link;
  /// For a linked call, the cell whose binding row names the export
  /// (addLinkSite, or plainImageLink); without one the call enters the
  /// export's descriptor on this core.
  std::optional<CellRef> holder;
  /// The signature the export publishes.
  std::optional<Signature> exported;
  /// What a message calls it, `plus from "lib:geo"`.
  std::string name;
};

struct SignedLink {
  /// The callee as a frame of the importing program.
  ResolvedLink link;
  Signature signature;
  std::vector<CellRef> instructions;
};

/// Assembles the frame that calls @p callee as @p signature, one answer at a
/// time (AnswerMode::Each), every answer on a stream: what Vprolog calls.
[[nodiscard]] Result<SignedLink> signLink(VortexCore &core, VortexVM &vm,
                                          const SignedCallee &callee,
                                          std::string_view signature);

/// A frame that takes a stream of values and answers the one list of them, for
/// a language that takes the answers of a function as a list.
struct ListFrame {
  CellRef descriptor{noCell};
  /// Its instructions, for the module that holds it.
  std::vector<CellRef> instructions;
};
[[nodiscard]] Result<ListFrame> listFrame(VortexCore &core, VortexVM &vm);

/// An imported name bound for calls.
struct BoundImport {
  /// What the program calls: the export, or for a signed import the frame
  /// that calls it.
  ImportTarget target;
  /// The frame's instructions, for the module that holds it.
  std::vector<CellRef> instructions;
  /// In a module build, the cell the frame's linked call names the export by,
  /// for addLinkSite with @p id and @p key.
  std::optional<CellRef> holder;
  ModuleId id;
  ExportKey key;
};

struct CalleeRequest {
  ModulePath path;
  ImportedName imported;
  /// Whether the program is being built as a module, whose calls are linked.
  bool building{false};
  AnswerMode mode{AnswerMode::Collect};
  /// Whether an answer of one value comes back as a cell, for a language that
  /// tells one value from several by the port; otherwise every answer comes
  /// as a stream.
  bool cellForOne{false};
  /// Whether several answers come back as one list, for a language that takes
  /// one answer from a call.
  bool listForSeveral{false};
  /// Names the importer in a refusal, "this query".
  std::string caller;
};

/// findImportTarget() for an import of @p name under @p signature: a view
/// asked for one list answers it as its `main.list`, and the parameters pick
/// among predicates of one name.
[[nodiscard]] Result<ImportTarget> findSignedTarget(const VortexVM &vm,
                                                    const std::string &path,
                                                    const std::string &name,
                                                    const Signature &signature,
                                                    const std::string &caller);

/// The signature under which an import that writes none calls @p target: what a
/// logic module declares of a predicate, which says that its last argument is
/// its answer. Nothing for any other export, whose form says how it is called,
/// or for a name of several arities.
[[nodiscard]] std::optional<Signature>
declaredSignature(const ImportTarget &target);

/// findImportTarget() for @p request, and with a signature the frame that
/// calls the export under it: a stream for each argument, an answer as
/// CalleeRequest::cellForOne says. The refusal says what is wrong with the
/// signature, or why the export does not fit it.
[[nodiscard]] Result<BoundImport> bindImport(VortexCore &core, VortexVM &vm,
                                             const CalleeRequest &request);

} // namespace zigzag::vortex::abi
