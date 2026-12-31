/**
 * @file epistemic_translate_ingress.cpp
 * @brief The agent-rank records signed ingress keeps (P19 I3-3a2): the
 *        audience identifier, read and planned for a transfer.
 *
 * The audience is carried by resume and upgrade alike (`i3-3-design.md` 8):
 * a device signs it into every message, so a new identifier after a resume
 * would refuse every device until each was reconfigured. The new program
 * mints its own shape header beside it; the copier appends the carried record
 * after that header.
 */
#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

#include "common/xanadu/vagent/runtime/epistemic_abi_clock.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_translate.hpp"
#include "common/xanadu/vagent/runtime/epistemic_translate_registry.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vagent::runtime {

namespace {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::vortex::mesh::ActorError;

bool isAudienceToken(std::string_view text) {
  return text.size() == 64 && std::ranges::all_of(text, [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

/// The record's token, when it is an audience record of the one shape the
/// routine writes: a single `token` field.
std::optional<std::string> tokenOf(const zigzag::ArenaManifold &arena,
                                   const ValueDims &vd, CellRef record) {
  const auto fields = fieldsOf(arena, vd, record);
  if (fields.size() != 1 ||
      arena.textOf(fields.front().first) != kAudienceTokenField ||
      !fields.front().second)
    return std::nullopt;
  auto token = arena.textOf(*fields.front().second);
  if (!isAudienceToken(token)) return std::nullopt;
  return token;
}

} // namespace

std::optional<std::string> audienceOf(const zigzag::ArenaManifold &arena,
                                      const CellRef agent,
                                      const DimRef epistemic,
                                      const ValueDims &vd) {
  for (const auto cell : zigzag::rankAfter(arena, agent, epistemic))
    if (arena.textOf(cell) == kAudienceRecordName)
      return tokenOf(arena, vd, cell);
  return std::nullopt;
}

std::expected<std::vector<CellRef>, TransferRefusal>
agentRankRecords(const zigzag::ArenaManifold &arena, const CellRef agent,
                 const OwnedGraphDims &dims, const TransferRoute route) {
  std::vector<CellRef> out;
  if (!dims.epistemic || !dims.vars || !dims.values) return out;
  const ValueDims vd{.vars   = *dims.vars,
                     .values = *dims.values,
                     .grab   = dims.grab.value_or(*dims.vars),
                     .step   = dims.step.value_or(*dims.vars)};
  const auto refuse = [&](TransferCode code, std::string subject) {
    return std::unexpected(
        TransferRefusal::make(code, route, ActorError::ExecutionFailed,
                              {.subject = std::move(subject)}));
  };
  bool haveAudience = false, haveLineage = false, haveTurnCounter = false,
       haveLedgerCounter  = false;
  const auto checkCounter = [&](CellRef cell, std::string_view fieldName) {
    const auto fields = fieldsOf(arena, vd, cell);
    if (fields.size() != 1 || arena.textOf(fields.front().first) != fieldName ||
        !fields.front().second)
      return false;
    const auto v = arena.asInt64(*fields.front().second);
    return v && *v >= 0;
  };
  for (const auto cell : zigzag::rankAfter(arena, agent, *dims.epistemic)) {
    const auto name = arena.textOf(cell);
    if (name == kShapeHeaderName || name == kStateVersionHeaderName) continue;
    if (name == kAudienceRecordName) {
      // One identifier per agent: two would leave the devices' choice to
      // whichever a reader met first.
      if (std::exchange(haveAudience, true) || !tokenOf(arena, vd, cell))
        return refuse(TransferCode::StateInconsistent,
                      std::string(kAudienceRecordName));
    } else if (name == kLineageRecordName) {
      // Two lineages would leave a rebase to whichever a reader met first.
      if (std::exchange(haveLineage, true) ||
          !clockLineageWellFormed(arena, dims, cell))
        return refuse(TransferCode::StateInconsistent,
                      std::string(kLineageRecordName));
    } else if (name == kTurnCounterRecordName) {
      if (std::exchange(haveTurnCounter, true) ||
          !checkCounter(cell, kTurnCounterField))
        return refuse(TransferCode::StateInconsistent,
                      std::string(kTurnCounterRecordName));
    } else if (name == kLedgerCounterRecordName) {
      if (std::exchange(haveLedgerCounter, true) ||
          !checkCounter(cell, kLedgerCounterField))
        return refuse(TransferCode::StateInconsistent,
                      std::string(kLedgerCounterRecordName));
    } else if (name == kVerVerRecordName) {
      const auto fields = fieldsOf(arena, vd, cell);
      if (fields.size() != 7)
        return refuse(TransferCode::StateInconsistent,
                      std::string(kVerVerRecordName));
      for (const auto &[fname, fval] : fields) {
        const auto fn = arena.textOf(fname);
        if (!ownsVerVerField(fn))
          return refuse(TransferCode::UnregisteredOwnedStructure, fn);
        if (!fval)
          return refuse(TransferCode::StateInconsistent,
                        std::string(kVerVerRecordName));
      }
      const auto textOf =
          [&](std::string_view fn) -> std::optional<std::string> {
        const auto c = fieldValue(arena, vd, cell, fn);
        return c ? std::optional{arena.textOf(*c)} : std::nullopt;
      };
      const auto intOf =
          [&](std::string_view fn) -> std::optional<std::int64_t> {
        const auto c = fieldValue(arena, vd, cell, fn);
        return c ? arena.asInt64(*c) : std::nullopt;
      };
      const auto evRef  = textOf(kVerVerEvidenceRef);
      const auto issuer = textOf(kVerVerIssuer);
      const auto inc    = intOf(kVerVerIncarnation);
      const auto seq    = intOf(kVerVerSequence);
      const auto action = textOf(kVerVerAction);
      const auto wallC  = fieldValue(arena, vd, cell, kVerVerWall);
      const auto wall   = wallC ? arena.asDouble(*wallC) : std::nullopt;
      const auto grant  = textOf(kVerVerGrantId);
      if (!evRef || evRef->empty() || !issuer || !isAudienceToken(*issuer) ||
          !inc || *inc < 0 || !seq || *seq < 0 || !action || action->empty() ||
          !wall || !std::isfinite(*wall) || !grant || grant->empty())
        return refuse(TransferCode::StateInconsistent,
                      std::string(kVerVerRecordName));
    } else {
      return refuse(TransferCode::UnregisteredOwnedStructure, "d.epistemic");
    }
    out.push_back(cell);
  }
  return out;
}

} // namespace xanadu::vagent::runtime
