#include "common/xanadu/vagent/staged_driver.hpp"

#include <format>

#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::noCell;
using zigzag::vortex::CellValue;

StagedDriver::StagedDriver()
    : ctx_(std::make_unique<zigzag::vortex::WorkerContext>()) {}

StagedDriver::~StagedDriver() = default;

std::expected<std::string, std::vector<Diagnostic>>
StagedDriver::addModule(std::string_view source) {
  auto artifacts = compileArtifacts(source);
  if (!artifacts) return std::unexpected(std::move(artifacts.error()));
  auto image = lowerProgram(artifacts->program, ctx_->core, ctx_->vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image) return std::unexpected(std::move(image.error()));
  // The module path is the ownModule cell's content — the same text
  // moduleNamed matches on the home+stdlib rank.
  const auto path = ctx_->arena.textOf(image->ownModule);
  modules_.push_back(StagedModule{.path = path, .image = std::move(*image)});
  return path;
}

std::optional<MetaRuntime> &StagedDriver::meta() {
  if (meta_ || metaFailed_) return meta_;
  // programRoot is core.home() — shared by every lowerProgram on this
  // context, so one bind set resolves every loaded module. agentCell is
  // the first module's primary agent: `self`/`agent_cell` builtins and
  // name-keyed runtime lookups see it, which is the documented bound.
  const CellRef agent =
      modules_.empty() || modules_.front().image.agentCell == noCell
          ? ctx_->core.home()
          : modules_.front().image.agentCell;
  auto binds =
      mintMetaBindSet(ctx_->arena, ctx_->core, ctx_->core.home(), agent);
  if (!binds) {
    metaFailed_ = true;
    return meta_;
  }
  meta_.emplace(ctx_->core, ctx_->vm, std::move(*binds));
  return meta_;
}

StageInvoke StagedDriver::invoke(std::string_view module, std::string_view def,
                                 std::vector<CellValue> args) {
  auto &m = meta();
  if (!m) {
    return StageInvoke{.refusal = StageInvoke::Refusal::Unavailable,
                       .detail  = "meta bind set unavailable"};
  }
  auto &meta        = *m;
  auto &arena       = ctx_->arena;
  const auto &mdims = meta.binds().dims;

  if (!meta.moduleNamed(module))
    return StageInvoke{.refusal = StageInvoke::Refusal::ModuleNotFound,
                       .detail  = std::string{module}};
  const auto sym = meta.symbolNamed(module, def);
  if (!sym)
    return StageInvoke{.refusal = StageInvoke::Refusal::SymbolNotFound,
                       .detail  = std::format("{}:{}", module, def)};

  const auto head =
      arena.linked(*sym, ctx_->core.dims().values, DimVector::POS);
  if (!head)
    return StageInvoke{
        .refusal = StageInvoke::Refusal::NoDescriptor,
        .detail  = std::format("{}:{} has no +d.values head", module, def)};

  // Scalar defs carry +d.entry → op; spine-bodied defs are +d.step roots
  // the fragment runner can't execute — report the class, not a VM fault.
  if (mdims.entry == noCell ||
      !arena.linked(*head, mdims.entry, DimVector::POS).has_value())
    return StageInvoke{.refusal = StageInvoke::Refusal::SpineBody,
                       .detail =
                           std::format("{}:{} is spine-bodied", module, def)};

  const auto outcome = meta.runFragment(*head, args);
  switch (outcome.refusal) {
  case MetaRunOutcome::Refusal::None:
    break;
  case MetaRunOutcome::Refusal::NotAHead:
    return StageInvoke{.refusal = StageInvoke::Refusal::NotAHead,
                       .detail  = outcome.detail};
  case MetaRunOutcome::Refusal::NoDescriptor:
    return StageInvoke{.refusal = StageInvoke::Refusal::NoDescriptor,
                       .detail  = outcome.detail};
  case MetaRunOutcome::Refusal::ArityMismatch:
    return StageInvoke{.refusal = StageInvoke::Refusal::ArityMismatch,
                       .detail  = outcome.detail};
  case MetaRunOutcome::Refusal::VmFault:
    return StageInvoke{.refusal = StageInvoke::Refusal::VmFault,
                       .detail  = outcome.detail};
  }
  if (!outcome.produced)
    return StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                       .detail  = outcome.detail};
  return StageInvoke{.refusal = StageInvoke::Refusal::None,
                     .result  = outcome.result,
                     .detail  = outcome.detail};
}

} // namespace xanadu::vagent
