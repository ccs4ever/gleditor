/**
 * @file frontend_runner.hpp
 * @brief The VPL, VQL, Vprolog and VLACE source routes of the mesh evaluator.
 *
 * The mesh core (vortex/mesh_evaluator) evaluates sealed artifacts and names
 * no front end; each source language reaches it through a SourceFrontend this
 * layer installs (design/vortex-module-abi.md §13.4, PR-6). Hosts that admit
 * source jobs pass sourceRoutes() to the evaluator, the job worker, or the
 * mesh command.
 *
 * A source job runs in a module context over its snapshot, so its code calls
 * the modules published there, whichever language each is written in. Nothing
 * is granted to them, and the job's budget bounds what they do too.
 */
#ifndef COMMON_XANADU_FRONTEND_RUNNER_HPP
#define COMMON_XANADU_FRONTEND_RUNNER_HPP

#include <memory>

#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"

namespace xanadu::frontend_runner {

/// The source routes. One immutable table, shared by every caller; the
/// routes hold no state, so worker threads may evaluate through it at once.
[[nodiscard]] const zigzag::vortex::mesh::SourceRoutes &sourceRoutes();

/// The same routes for a worker that keeps a revocation list: a job's call
/// into a module that @p revocations names is refused.
[[nodiscard]] zigzag::vortex::mesh::SourceRoutes
sourceRoutes(std::shared_ptr<zigzag::vortex::abi::RevocationList> revocations);

/// mesh::evaluate over sourceRoutes().
[[nodiscard]] std::expected<zigzag::vortex::mesh::EvaluatedValue, std::string>
evaluate(zigzag::vortex::mesh::Frontend frontend, std::string_view source,
         zigzag::vortex::mesh::EvaluationBudget budget,
         const zigzag::Manifold *snapshot          = nullptr,
         const xanadu::SpanReader *reader          = nullptr,
         zigzag::vortex::mesh::SyntaxLimits syntax = {});

} // namespace xanadu::frontend_runner

#endif // COMMON_XANADU_FRONTEND_RUNNER_HPP
