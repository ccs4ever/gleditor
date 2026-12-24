/**
 * @file compile_limits.hpp
 * @brief The compile and static-analysis ceilings of VQL as
 *        `system://settings` rows, and the live snapshot the compiler reads
 *        where it checks (design/projects/limits-as-settings.md §1.4, card L3).
 *
 * Standard library only. Each member is the default of its row, so the seeded
 * setting, the reader and the engine fallback cannot disagree. The structs
 * that used to hold these numbers (`CompilationOptions::Limits`,
 * `ContractLimits`, `StaticFunctorProgramLimits`, `FrameEligibilityLimits`,
 * `RelationJoinLimits::maxPolicyBytes`) take their defaults from the snapshot,
 * so a request that names none gets the setting and a request that names one
 * still wins.
 *
 * A stop at one of these carries the row's key as data
 * (`CompilationResult::limitKey`, `FrameEligibilityError::limitKey`,
 * `RelationJoinError::limitKey`), written once in `limit` below.
 */
#ifndef COMMON_XANADU_VQL_COMPILE_LIMITS_HPP
#define COMMON_XANADU_VQL_COMPILE_LIMITS_HPP

#include <array>
#include <cstddef>
#include <memory>
#include <string_view>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/limit_snapshot.hpp"

namespace xanadu::vql {

/// The keys, each written once and used by both the row and the stop.
namespace limit {
inline constexpr std::string_view compileMaxFrameVariants =
    "vql.compile.max_named_frame_variants";
inline constexpr std::string_view compileMaxOpcodes =
    "vql.compile.max_generated_opcodes";
inline constexpr std::string_view compileMaxDescriptorRecords =
    "vql.compile.max_frame_descriptor_records";
inline constexpr std::string_view compileMaxTemplateWork =
    "vql.compile.max_closed_functor_template_work";
inline constexpr std::string_view compileMaxCaptureWork =
    "vql.compile.max_closure_capture_work";
inline constexpr std::string_view compileMaxContractEmissions =
    "vql.compile.max_contract_emissions";
inline constexpr std::string_view contractMaxNodes = "vql.contract.max_nodes";
inline constexpr std::string_view contractMaxNesting =
    "vql.contract.max_nesting";
inline constexpr std::string_view staticFunctorMaxNodes =
    "vql.static_functor.max_nodes";
inline constexpr std::string_view staticFunctorMaxDepth =
    "vql.static_functor.max_depth";
inline constexpr std::string_view staticFunctorMaxWork =
    "vql.static_functor.max_work";
inline constexpr std::string_view frameEligibilityMaxNodes =
    "vql.frame_eligibility.max_nodes";
inline constexpr std::string_view frameEligibilityMaxDepth =
    "vql.frame_eligibility.max_depth";
inline constexpr std::string_view frameEligibilityMaxWork =
    "vql.frame_eligibility.max_work";
inline constexpr std::string_view captureMaxNodes =
    "vql.functor_capture.max_nodes";
inline constexpr std::string_view captureMaxDepth =
    "vql.functor_capture.max_depth";
inline constexpr std::string_view shapeMaxFollowDepth =
    "vql.shape.max_follow_depth";
inline constexpr std::string_view joinMaxPolicyBytes =
    "vql.join.max_policy_bytes";
inline constexpr std::string_view parseMaxNesting = "vql.parse.max_nesting";
} // namespace limit

struct VqlCompileLimits {
  // CompilationOptions::Limits: independent per-request ceilings.
  std::size_t maxNamedFrameVariants{1024};
  std::size_t maxGeneratedOpcodes{100'000};
  std::size_t maxFrameDescriptorRecords{100'000};
  std::size_t maxClosedFunctorTemplateWork{1'000'000};
  std::size_t maxClosureCaptureWork{1'000'000};
  std::size_t maxContractEmissions{65'536};
  // ContractLimits: one contract's cell tree, checked while walking.
  std::size_t contractMaxNodes{64 * 1024};
  std::size_t contractMaxNesting{128};
  // StaticFunctorProgramLimits.
  std::size_t staticFunctorMaxNodes{100'000};
  std::size_t staticFunctorMaxDepth{256};
  std::size_t staticFunctorMaxWork{1'000'000};
  // FrameEligibilityLimits.
  std::size_t frameEligibilityMaxNodes{100'000};
  std::size_t frameEligibilityMaxDepth{256};
  std::size_t frameEligibilityMaxWork{1'000'000};
  // functor_capture.cpp's scan budget.
  std::size_t captureMaxNodes{100'000};
  std::size_t captureMaxDepth{256};
  // How far a shape is followed through definitions.
  std::size_t shapeMaxFollowDepth{64};
  // RelationJoinLimits::maxPolicyBytes.
  std::size_t joinMaxPolicyBytes{4096};
  // The parser's nesting: how deeply one query may nest paths, predicates,
  // values, blocks and types before it is refused. The deepest nest in this
  // repository's sources and tests is 6 brackets.
  std::size_t parseMaxNesting{256};
  bool operator==(const VqlCompileLimits &) const = default;
};

/// In the order they are seeded. The depth rows bound native recursion, so
/// raising one is a crash before it is a refusal once the stack runs out
/// (limits-as-settings.md §3.5; card L4 measures the stack and sets their
/// `max`).
inline constexpr std::array kVqlCompileLimitRows{
    xanadu::limitRow<&VqlCompileLimits::maxNamedFrameVariants>(
        limit::compileMaxFrameVariants, "variants",
        "named frame variants one VQL compile may generate",
        "a query that needs more is refused"),
    xanadu::limitRow<&VqlCompileLimits::maxGeneratedOpcodes>(
        limit::compileMaxOpcodes, "opcodes",
        "opcodes one VQL compile may generate"),
    xanadu::limitRow<&VqlCompileLimits::maxFrameDescriptorRecords>(
        limit::compileMaxDescriptorRecords, "records",
        "frame descriptor records one VQL compile may reserve"),
    xanadu::limitRow<&VqlCompileLimits::maxClosedFunctorTemplateWork>(
        limit::compileMaxTemplateWork, "work units",
        "closed-functor template work one VQL compile may spend: template "
        "bindings, steps, dimension-name bytes and typed literal-predicate "
        "keys",
        "it does not cap all CPU or arena work"),
    xanadu::limitRow<&VqlCompileLimits::maxClosureCaptureWork>(
        limit::compileMaxCaptureWork, "work units",
        "closure capture work one VQL compile may spend after scope "
        "analysis: callsites and callee and capture name bytes"),
    xanadu::limitRow<&VqlCompileLimits::maxContractEmissions>(
        limit::compileMaxContractEmissions, "emissions",
        "opcodes one compiled contract graph may emit"),
    xanadu::limitRow<&VqlCompileLimits::contractMaxNodes>(
        limit::contractMaxNodes, "cells",
        "cells one contract's tree may hold, counted while it is read, before "
        "an imported tree allocates an AST"),
    xanadu::limitRow<&VqlCompileLimits::contractMaxNesting>(
        limit::contractMaxNesting, "levels",
        "levels one contract's tree may nest",
        "the reader recurses once per level",
        xanadu::nativeDepthBounds(1536)),
    xanadu::limitRow<&VqlCompileLimits::staticFunctorMaxNodes>(
        limit::staticFunctorMaxNodes, "nodes",
        "AST nodes one static functor program may hold"),
    xanadu::limitRow<&VqlCompileLimits::staticFunctorMaxDepth>(
        limit::staticFunctorMaxDepth, "levels",
        "levels one static functor program may nest",
        "the encoder recurses once per level",
        xanadu::nativeDepthBounds(2048)),
    xanadu::limitRow<&VqlCompileLimits::staticFunctorMaxWork>(
        limit::staticFunctorMaxWork, "work units",
        "work one static functor program may spend when its caller names no "
        "smaller budget"),
    xanadu::limitRow<&VqlCompileLimits::frameEligibilityMaxNodes>(
        limit::frameEligibilityMaxNodes, "nodes",
        "AST nodes the walk that decides tail and frame eligibility may "
        "visit"),
    xanadu::limitRow<&VqlCompileLimits::frameEligibilityMaxDepth>(
        limit::frameEligibilityMaxDepth, "levels",
        "levels the frame-eligibility walk may nest",
        "the walk recurses once per level",
        xanadu::nativeDepthBounds(1024)),
    xanadu::limitRow<&VqlCompileLimits::frameEligibilityMaxWork>(
        limit::frameEligibilityMaxWork, "work units",
        "AST-node and copied-metadata units one bounded frame-eligibility "
        "scope walk may charge"),
    xanadu::limitRow<&VqlCompileLimits::captureMaxNodes>(
        limit::captureMaxNodes, "nodes",
        "AST nodes the functor capture walk may visit"),
    xanadu::limitRow<&VqlCompileLimits::captureMaxDepth>(
        limit::captureMaxDepth, "levels",
        "levels the functor capture walk may nest",
        "the walk recurses once per level",
        xanadu::nativeDepthBounds(1536)),
    xanadu::limitRow<&VqlCompileLimits::shapeMaxFollowDepth>(limit::shapeMaxFollowDepth,
        "definitions",
        "definitions a shape is followed through to decide that a call "
        "returns one",
        "a longer chain is treated as returning no shape; it is no stop",
        xanadu::nativeDepthBounds(512)),
    xanadu::limitRow<&VqlCompileLimits::joinMaxPolicyBytes>(
        limit::joinMaxPolicyBytes, "bytes",
        "bytes one relation join key policy may name"),
    xanadu::limitRow<&VqlCompileLimits::parseMaxNesting>(
        limit::parseMaxNesting, "levels",
        "how deeply one VQL query may nest (a bracket, a predicate, a "
        "closure, a block or a type) before the parser refuses it",
        "the parser, the compiler and the tree's destructor each recurse once "
        "per level",
        xanadu::nativeDepthBounds(2560)),
};

/// The snapshot the compiler reads where it checks. `EngineLimits::
/// applyLanguages` is the writer.
[[nodiscard]] inline LimitSnapshot<VqlCompileLimits> &vqlCompileSnapshot() {
  static LimitSnapshot<VqlCompileLimits> snapshot;
  return snapshot;
}
/// The limits in force now.
[[nodiscard]] inline std::shared_ptr<const VqlCompileLimits>
vqlCompileLimits() {
  return vqlCompileSnapshot().get();
}
/// Puts @p limits in force for a scope (a test).
using ScopedVqlCompileLimits = ScopedLimitSnapshot<VqlCompileLimits>;

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_COMPILE_LIMITS_HPP
