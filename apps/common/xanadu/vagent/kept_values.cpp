#include "kept_values.hpp"

#include <optional>
#include <utility>

namespace xanadu::vagent {

using zigzag::CellRef;
using zigzag::vortex::Absent;
using zigzag::vortex::CellValue;
using zigzag::vortex::HostAnswer;
using zigzag::vortex::HostRequest;

KeptValues::KeptValues(zigzag::vortex::VortexVM &vm) : vm_(vm) {
  std::ignore = vm.setHostService(
      std::string{kKeepService},
      [this](const HostRequest &request) -> HostAnswer {
        for (std::size_t i = 0; i + 1 < request.arguments.size(); i += 2)
          values_.insert_or_assign(
              std::string{request.core.arena().textOf(request.arguments[i])},
              request.core.render(request.arguments[i + 1])
                  .value_or(CellValue{Absent{}}));
        return std::nullopt;
      });
  std::ignore = vm.setHostService(
      std::string{kKeptService},
      [this](const HostRequest &request) -> HostAnswer {
        auto &core       = request.core;
        const auto field = request.arguments.size() == 1
                               ? core.arena().textOf(request.arguments[0])
                               : std::string_view{};
        const auto found = values_.find(std::string{field});
        if (found == values_.end())
          return std::unexpected(
              "the agent handed over no value of its field '" +
              std::string{field} + "'");
        const CellRef cell = core.arena().makeCell();
        if (std::holds_alternative<Absent>(found->second))
          zigzag::expectWritten(core.arena().setAbsent(cell));
        else
          core.writeValue(cell, 0, std::nullopt, found->second);
        return cell;
      });
}

KeptValues::~KeptValues() {
  for (const auto service : {kKeepService, kKeptService})
    std::ignore = vm_.setHostService(std::string{service}, {});
}

} // namespace xanadu::vagent
