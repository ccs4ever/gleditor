#pragma once

// A fragment descriptor's field record, read the way the runtime reads it:
// each field hangs on its own dimension (d.fragment-result,
// d.fragment-produced, d.fragment-pure, ...), so the dimension is the
// field's identity and no key text is matched.

#include <optional>
#include <string_view>

#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace xanadu::vagent::test {

[[nodiscard]] inline std::optional<zigzag::CellRef>
descriptorRecord(zigzag::vortex::VortexCore &core, zigzag::CellRef descriptor,
                 std::string_view key) {
  const auto &dims  = core.dims();
  const auto fields = fragmentRecordDims(core);
  zigzag::DimRef dim{};
  if (key == "result")
    dim = dims.fragmentResult;
  else if (key == "produced")
    dim = dims.fragmentProduced;
  else if (key == "pure")
    dim = fields.pure;
  else if (key == "closed")
    dim = fields.closed;
  else if (key == "arity")
    dim = fields.arity;
  else
    return std::nullopt;
  return core.arena().linked(descriptor, dim, zigzag::Posward);
}

} // namespace xanadu::vagent::test
