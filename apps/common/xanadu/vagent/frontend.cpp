#include "common/xanadu/vagent/frontend.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

#include "common/xanadu/vagent/expand.hpp"
#include "common/xanadu/vagent/interface.hpp"
#include "common/xanadu/vagent/subset.hpp"

namespace xanadu::vagent {

namespace {

/// Puts each declaration that @p program imports among its own, with those of
/// its module that it names, and takes its name off the import. What cannot be
/// imported is left for the checker to say.
std::vector<Diagnostic> takeDeclarations(Program &program,
                                         const ImportResolver &imports) {
  std::vector<Diagnostic> out;
  std::vector<Decl> taken;
  std::erase_if(program.imports, [&](Import &imported) {
    const auto took = std::erase_if(imported.symbols, [&](const auto &symbol) {
      auto found = imports(imported.path, symbol);
      if (!found || found->declarations.empty()) return false;
      for (auto &decl : found->declarations) {
        const auto same = [&](const Decl &other) {
          return other.name == decl.name;
        };
        const auto own    = std::ranges::find_if(program.declarations, same);
        const auto had    = std::ranges::find_if(taken, same);
        const auto *other = own != program.declarations.end() ? &*own
                            : had != taken.end()              ? &*had
                                                              : nullptr;
        if (other == nullptr) {
          placeAt(decl, imported.loc);
          taken.push_back(std::move(decl));
        } else if (!sameDeclaration(*other, decl)) {
          out.push_back(
              {DiagnosticCode::DuplicateName,
               std::format("import of '{}' from '{}' brings its own '{}', and "
                           "the program has another one of that name",
                           symbol.name, imported.path, decl.name),
               imported.loc});
        }
      }
      return true;
    });
    return took != 0 && imported.symbols.empty();
  });
  program.declarations.insert(program.declarations.begin(),
                              std::make_move_iterator(taken.begin()),
                              std::make_move_iterator(taken.end()));
  return out;
}

} // namespace

std::expected<CompileArtifacts, std::vector<Diagnostic>>
compileArtifacts(std::string_view source, FrontendLimits limits,
                 const ImportResolver *imports) {
  // Stage 1 — parse the whole unit.
  Parser parser(source, limits.parse);
  auto program = parser.parseProgram();
  if (!program) return std::unexpected(std::vector{program.error()});
  if (limits.subset)
    if (auto outside = outsideSubset(*program); !outside.empty())
      return std::unexpected(std::move(outside));
  // An imported event, record, predicate, question or capacity is a
  // declaration of this program from here on.
  if (imports != nullptr)
    if (auto refused = takeDeclarations(*program, *imports); !refused.empty())
      return std::unexpected(std::move(refused));
  // Stage 2 — resolve: stamp every evaluated Identifier's binding identity
  // (scope id plus binding ordinal), one scope truth shared with the
  // checker's env walk. `seeds` collects each code"…" literal's env
  // snapshot and mint watermarks for stage 3's per-literal resume.
  LiteralSeeds seeds;
  auto resolved = resolve(*program, &seeds, limits.resolve);
  if (!resolved) return std::unexpected(std::move(resolved.error()));
  // Stage 3 — expand: the phase-1 skeleton parses and narrows each
  // code"…" body into the fragment table and refuses residual
  // Splice/Static nodes with the named DiagnosticCode::Unsupported;
  // phase 2 adds the composed-tree rewriting.
  auto expanded =
      expand(*program, seeds, {limits.parse, limits.resolve, limits.check});
  if (!expanded) return std::unexpected(std::move(expanded.error()));
  // §5.3's env records ride the fragment table into check(): expand's
  // capture set is program-wide (one cap$N alias per captured binding,
  // aliases reused across literals), so each record's env names every
  // capture — an alias only ever appears where the rename placed it.
  for (auto &entry : expanded->fragments)
    for (const auto &[alias, capture] : expanded->captures)
      entry.second.env[alias] = capture.captured;
  // Stage 4 — check the merged tree once, with the fragment table the
  // expand stage produced so a record-less literal is a named refusal.
  // `info` collects the per-fragment result/purity/closed/arity table
  // phase 3's descriptors carry.
  FragmentInfoMap info;
  auto checked =
      check(*program, expanded->fragments, limits.check, &info, imports);
  if (!checked) return std::unexpected(std::move(checked.error()));
  return CompileArtifacts{std::move(*program), std::move(*expanded),
                          std::move(info)};
}

std::expected<Program, std::vector<Diagnostic>>
compile(std::string_view source, FrontendLimits limits,
        const ImportResolver *imports) {
  auto artifacts = compileArtifacts(source, limits, imports);
  if (!artifacts) return std::unexpected(std::move(artifacts.error()));
  return std::move(artifacts->program);
}

} // namespace xanadu::vagent
