#ifndef COMMON_XANADU_VAGENT_INLANG_IMPORTS_HPP
#define COMMON_XANADU_VAGENT_INLANG_IMPORTS_HPP

/**
 * @file inlang_imports.hpp
 * @brief What a program that the in-language stages compile takes from other
 *        modules.
 *
 * The stages know no modules: the host looks each imported name up, as it does
 * for the C++ compiler, and hands the stages its types and how it is called
 * (design/vagent-metacircular-compiler-implementation.md). What they then leave
 * to be linked is done here.
 */

#include <expected>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/checker.hpp"
#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vagent/inlang_emitter.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace xanadu::vagent {

class InlangImports {
public:
  InlangImports(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm)
      : core_(core), vm_(vm) {}

  /// Looks up what the R1 tree @p program imports. A declaration goes among the
  /// program's own, and its name off the import. @p imports is null where no
  /// modules can be loaded. An error is "LINE:COLUMN: why".
  [[nodiscard]] std::expected<void, std::string>
  take(zigzag::CellRef program, const ImportResolver *imports);

  /// Has the bodies compiled with the table of defs @p table see the names, and
  /// with @p views follow the links of a cell that may be a view.
  void nameIn(zigzag::CellRef table, bool views);

  /// Whether another module gives or takes cells here.
  [[nodiscard]] bool any() const { return !targets_.empty(); }

  /// Gives what @p wait names in the code of a body what it needs. An error is
  /// why there is none.
  [[nodiscard]] std::expected<void, std::string> link(const InlangLink &wait);

  /// The cells that a linked call names an export by.
  std::vector<ImportLinkSite> linkSites;
  /// The instructions made for the calls.
  std::vector<zigzag::CellRef> ops;

private:
  using Target = zigzag::vortex::abi::ImportTarget;

  std::expected<void, std::string> takeOne(zigzag::CellRef import,
                                           const ImportResolver &imports,
                                           const std::string &caller,
                                           zigzag::CellRef &last);
  void describe(const std::string &name, const ImportedExport &found,
                const Target &target);
  zigzag::CellRef describeCall(const ImportedExport &found,
                               const Target &target, std::size_t count);

  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;
  std::map<std::string, Target, std::less<>> targets_;
  std::vector<zigzag::CellRef> entries_; ///< a rank, from a head on
  std::optional<zigzag::CellRef> listFrame_;
  std::optional<zigzag::CellRef> viewFrame_;
  bool late_{false}; ///< one gives lists with parts still to be evaluated
};

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_INLANG_IMPORTS_HPP
