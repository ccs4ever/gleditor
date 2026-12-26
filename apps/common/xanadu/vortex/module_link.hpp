#pragma once
/**
 * @file module_link.hpp
 * @brief The link a LinkedCall makes from one module to another's export
 *        (vortex-module-abi-extensions.md §9, OAF-23).
 *
 * A LinkedCall's first operand names a binding row of its own module's
 * manifest: the row under a dependency record, whose text is the remote
 * export's name and whose d.module.arity row, when present, its arity. The
 * dependency record holds the callee module's id. The link resolves only
 * when that id is still the current module at its path on the d.stdlib
 * rank and no trusted revocation names it; a refusal is Unresolved with a
 * LinkDetail saying which rule failed.
 */

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"
#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {
class VortexVM;
}

namespace zigzag::vortex::abi {

/// What a binding row says: who links, to which module id, for which key.
struct LinkSite {
  CellRef caller{noCell};
  ModulePath callerPath;
  ModuleId target;
  ExportKey key;
  /// The name the importer calls it by, and the signature it wrote, when the
  /// row records them.
  std::optional<std::string> localAlias{};
  std::optional<std::string> signature{};
};

/// Reads @p binding as a binding row of a module's dependency record.
/// Malformed{MalformedDescriptor} when it is not one.
[[nodiscard]] Result<LinkSite> readLinkSite(const VortexCore &core,
                                            const ModuleDimensions &dims,
                                            CellRef binding);

/// How a call site passes its actuals: as InvokeFrame does (one operand per
/// argument port) or as ApplyClosure does after its handle (mode, hidden
/// context, count, then a name and a stream per actual).
enum class CallForm : std::uint8_t { Frame, Closure };

/// The callee a link resolved to.
struct ResolvedLink {
  CellRef module{noCell};
  CellRef symbol{noCell};
  /// The frame or closure descriptor the call enters.
  CellRef descriptor{noCell};
  SymbolKind kind{SymbolKind::Routine};
  CallForm form{CallForm::Frame};
  /// The actuals a call may pass: the argument ports of a frame, or the
  /// closure descriptor's formal range.
  std::size_t minFormals{0};
  std::size_t maxFormals{0};
  bool variadic{false};
  /// The outputs a call site binds.
  std::size_t resultPorts{0};
  /// Code that runs from an instance's image: a wing-bound Routine or
  /// Generator, or a Fragment. The call reads as a closure's (its actuals
  /// explicit, its answer a stream), and @p descriptor is the export's entry,
  /// which the calling instance's image of the module runs. A plain run has
  /// no instance, so only a module build can call it.
  /// A PredicateSet is called this way too: its clauses are compiled when an
  /// instance is made. A call passes every argument of the predicate, an open
  /// one as an unbound variable, and answers once per solution: true when
  /// no argument was open, the value of the one that was, or a Tuple term of
  /// the open ones in order.
  bool image{false};
  /// The callee reads what form of answer the call can take, so a call may ask
  /// for a lazy one (callAnswerLazy, ext.lazy).
  bool lazyAnswers{false};
  /// Which formals take a lazy value as it is, in order; a formal past the end
  /// takes a value evaluated in full. A callee that reads the form of answer
  /// (@p lazyAnswers) takes one in every formal, and so does a predicate, whose
  /// clauses evaluate it where they need it; another says so in its export's
  /// kLazyFormalsPayload.
  std::vector<bool> lazyFormals;
  [[nodiscard]] bool takesLazy(const std::size_t formal) const {
    return lazyAnswers || (predicate() && image) ||
           (formal < lazyFormals.size() && lazyFormals[formal]);
  }
  [[nodiscard]] bool predicate() const noexcept {
    return kind == SymbolKind::PredicateSet;
  }
};

/// The payload block of an export that takes a lazy value in some formal: text
/// with one letter per formal, `l` for lazy and `s` for a value. Optional: a
/// caller that does not know it passes values.
inline constexpr std::string_view kLazyFormalsPayload = "vortex.lazy-formals";
inline constexpr std::uint32_t kLazyFormalsVersion    = 1;

/// That block for @p formals, its text in a fresh cell of @p core.
[[nodiscard]] PayloadBlock lazyFormalsPayload(VortexCore &core,
                                              const std::vector<bool> &formals);

/// The argument that leaves a predicate's position open, in every frontend.
inline constexpr std::string_view kOpenArgument{"_"};

/// The key of the Generator a View export is called through: a frontend that
/// exports a view under `name` exports its cells, in the order the view
/// presents them, as this Generator of no arguments.
[[nodiscard]] std::string viewCellsKey(std::string_view name);
/// The key of the Generator that answers the same cells as one list, a
/// matrix's rows each a list of their own: what an import whose signature asks
/// for a list calls instead.
[[nodiscard]] std::string viewListKey(std::string_view name);

/// A definition of a source file that its module does not export, and why: the
/// others can still be imported.
struct LeftOut {
  std::string name;
  std::string why;
};

/// Resolves @p binding against @p core's d.stdlib rank and @p revocations
/// (none: nothing is revoked). Unresolved{LinkDetail} for a module that is
/// unpublished, superseded at its path or revoked; MissingSymbol for a key
/// the module does not export; Unsupported for a kind or convention a
/// linked call cannot enter: one that is not a capture-free Routine or
/// Generator over a frame, closure or wing, a Fragment, or a PredicateSet.
[[nodiscard]] Result<ResolvedLink>
resolveLink(const VortexVM &vm, const ModuleDimensions &dims, CellRef binding,
            const RevocationList::Snapshot *revocations);

/// The rules a link follows on the version of @p module, published under
/// @p target: no trusted revocation names it, and it is the current module at
/// its path. Unresolved{LinkDetail} when one fails; @p subject says in the
/// message who depends on it. A lazy value handed over by a module follows the
/// same rules each time its code is about to run (ext.lazy).
[[nodiscard]] std::optional<Fault>
versionRefusal(const VortexCore &core, const ModuleDimensions &dims,
               CellRef module, const SymbolRef &target,
               const std::string &subject,
               const RevocationList::Snapshot *revocations);

/// The export @p key of @p module as a linked call's callee, with no version
/// or revocation rule: what resolveLink checks once those have passed, and
/// what a compiler reads to plan a call. @p caller names the importer in a
/// refusal.
[[nodiscard]] Result<ResolvedLink>
resolveCallTarget(const VortexVM &vm, const ModuleDimensions &dims,
                  CellRef module, const ExportKey &key,
                  const std::string &caller);

/// The signature the export @p symbol publishes (kSignaturePayload), or none.
[[nodiscard]] Result<std::optional<Signature>>
publishedSignature(const VortexCore &core, const ModuleDimensions &dims,
                   CellRef symbol);

/// A frontend's `import`: the current module at @p path on the compiling
/// core and its export @p key as a callee (a source-level import of a
/// Routine or Generator, OAF-23 step 2). A module build links it with
/// addDependency and addLinkSite on @p id; a plain run calls @p descriptor
/// directly, since it lives on the same core.
///
/// A name that no export has by itself can name a predicate, whose key also
/// holds its arity, or a view, which is called through its viewCellsKey.
struct ImportTarget {
  ResolvedLink link;
  ModuleId id;
  ModulePath path;
  ExportKey key;
  /// The predicates of the same name at other arities, by ascending arity.
  std::vector<ImportTarget> overloads;
  /// What the export publishes about its arguments and answers, or, for the
  /// target of a signed import, what the import wrote.
  std::optional<Signature> signature{};
  /// The descriptor is a frame of the importing program itself, a signed
  /// call's (signed_call.hpp): entered with InvokeFrame, with no link site,
  /// in a module build as in a plain run.
  bool local{false};
  /// The predicate a call of @p arguments arguments means, or this target.
  [[nodiscard]] const ImportTarget &
  forArguments(std::size_t arguments) const noexcept;
};
[[nodiscard]] Result<ImportTarget> findImportTarget(const VortexVM &vm,
                                                    const ModulePath &path,
                                                    const ExportKey &key,
                                                    const std::string &caller);

/// A plain run's call into image code (§9.3, amended 2026-12-23): a plain
/// run has no manifest and no instance, so the call's binding row hangs from
/// a dependency record of a caller cell of its own, and the context makes a
/// scratch instance of @p target's module for the run, which goes when the
/// run that used it ends. Answers the holder to pass a LinkedCall or
/// LinkedCallEach as its first operand.
[[nodiscard]] Result<CellRef> plainImageLink(VortexVM &vm,
                                             const ImportTarget &target);

/// The value export @p key of @p module stands for: the root of its
/// @p payload block, or, with no payload named, its definition entry. A
/// LinkedValue's answer once the version rule has passed; @p caller names the
/// importer in a refusal.
[[nodiscard]] Result<CellRef> exportValue(const VortexCore &core,
                                          const ModuleDimensions &dims,
                                          CellRef module, const ExportKey &key,
                                          std::string_view payload,
                                          const std::string &caller);

/// A linked LinkedValue's value (ext.linked-calls): @p binding resolved as
/// resolveLink resolves it, then exportValue of the export it names.
[[nodiscard]] Result<CellRef>
resolveValueLink(const VortexCore &core, const ModuleDimensions &dims,
                 CellRef binding, std::string_view payload,
                 const RevocationList::Snapshot *revocations);

/// One LinkedValue op of a module: its flags, the cell its operand 1 names
/// (a binding row when the flags say linked) and its payload namespace.
struct ValueSite {
  CellRef op{noCell};
  std::int64_t flags{0};
  CellRef target{noCell};
  std::string payload;
};

/// Every LinkedValue op of @p module, in op order.
[[nodiscard]] std::vector<ValueSite> valueSitesOf(const VortexCore &core,
                                                  const ModuleDimensions &dims,
                                                  CellRef module);

/// A plain run's LinkedValue of a value with state (kLinkedValueInstance):
/// a binding row of its own, as plainImageLink makes, for export @p key of
/// the module @p id at @p path, and the context's scratch instance of that
/// module with its own cell for the value, made before the run. Answers the
/// holder to pass as the op's operand 1.
[[nodiscard]] Result<CellRef> plainValueLink(VortexVM &vm, const ModuleId &id,
                                             const ModulePath &path,
                                             const std::string &key,
                                             std::string_view payload);

/// Makes a plain run ready to call @p target, whose code the run enters
/// directly. That code may itself call image code, in a module it imports or
/// one further on, and then needs an instance as plainImageLink's callee
/// does: the context makes the scratch instance of @p target's module, whose
/// closure holds every module it reaches.
[[nodiscard]] Result<void> preparePlainCall(VortexVM &vm,
                                            const ImportTarget &target);

/// Every binding row of @p module's dependency records, in record order.
[[nodiscard]] std::vector<CellRef> bindingRowsOf(const VortexCore &core,
                                                 const ModuleDimensions &dims,
                                                 CellRef module);

/// Every binding row the LinkedCall ops of @p module name, in op order.
[[nodiscard]] std::vector<CellRef> linkSitesOf(const VortexCore &core,
                                               const ModuleDimensions &dims,
                                               CellRef module);

} // namespace zigzag::vortex::abi
