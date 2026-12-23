/**
 * @file frontend_runner.hpp
 * @brief The VPL, VQL, Vprolog and VLACE source routes of the mesh evaluator.
 *
 * The mesh core (vortex/mesh_evaluator) evaluates sealed artifacts and names
 * no front end; each source language reaches it through a SourceFrontend this
 * layer installs (design/vortex-module-abi.md §13.4, PR-6). Hosts that admit
 * source jobs pass sourceRoutes() to the evaluator, the job worker, or the
 * mesh command.
 */
#ifndef COMMON_XANADU_FRONTEND_RUNNER_HPP
#define COMMON_XANADU_FRONTEND_RUNNER_HPP

#include "common/xanadu/vortex/mesh_evaluator.hpp"

namespace xanadu::frontend_runner {

/// The four source routes. One immutable table, shared by every caller; the
/// routes hold no state, so worker threads may evaluate through it at once.
[[nodiscard]] const zigzag::vortex::mesh::SourceRoutes &sourceRoutes();

/// mesh::evaluate over sourceRoutes().
[[nodiscard]] std::expected<zigzag::vortex::mesh::EvaluatedValue,
                            zigzag::vortex::mesh::MeshRefusal>
evaluate(zigzag::vortex::mesh::Frontend frontend, std::string_view source,
         zigzag::vortex::mesh::EvaluationBudget budget,
         const zigzag::Manifold *snapshot          = nullptr,
         const xanadu::SpanReader *reader          = nullptr,
         zigzag::vortex::mesh::SyntaxLimits syntax =
             zigzag::vortex::mesh::meshLimits()->syntax);

} // namespace xanadu::frontend_runner

#endif // COMMON_XANADU_FRONTEND_RUNNER_HPP
