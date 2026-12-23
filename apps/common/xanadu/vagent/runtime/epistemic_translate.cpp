#include "common/xanadu/vagent/runtime/epistemic_translate.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <ranges>
#include <unordered_set>
#include <utility>

#include "common/xanadu/provenance.hpp"
#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_calibration.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_groups.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_limits.hpp"
#include "common/xanadu/vagent/runtime/epistemic_translate_registry.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include <gleditor/logging.hpp>

namespace xanadu::vagent::runtime {

namespace {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::vortex::mesh::ActorError;

constexpr auto kFailed     = ActorError::ExecutionFailed;
constexpr const char *kLog = "vortex.agent";

std::vector<CellRef> ranked(const zigzag::ArenaManifold &arena, CellRef owner,
                            const std::optional<DimRef> &dim) {
  return dim ? zigzag::rankAfter(arena, owner, *dim) |
                   std::ranges::to<std::vector<CellRef>>()
             : std::vector<CellRef>{};
}

bool isToken(std::string_view text) {
  return text.size() == 64 && std::ranges::all_of(text, [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

/// A refusal subject for a cell whose text is not a token: a refusal may
/// carry names and tokens, never a cell's own text, which can be document
/// text or key material (S-4). The hash prefix still tells two cells apart.
std::string subjectFor(std::string_view role, std::string_view text) {
  if (isToken(text)) return std::string(text);
  return std::string(role) + " sha256:" + xanadu::sha256Hex(text).substr(0, 16);
}

std::optional<ValueDims> valueDimsOf(const OwnedGraphDims &dims) {
  if (!dims.vars || !dims.values) return std::nullopt;
  return ValueDims{.vars   = *dims.vars,
                   .values = *dims.values,
                   .grab   = dims.grab.value_or(*dims.vars),
                   .step   = dims.step.value_or(*dims.vars)};
}

std::optional<std::string> textField(const zigzag::ArenaManifold &arena,
                                     const ValueDims &vd, CellRef owner,
                                     std::string_view name) {
  const auto cell = fieldValue(arena, vd, owner, name);
  return cell ? std::optional{arena.textOf(*cell)} : std::nullopt;
}

} // namespace

// -- Keys
// ----------------------------------------------------------------------

std::optional<ArbitrationPolicy>
decodePolicy(const zigzag::ArenaManifold &arena, const ValueDims &vd,
             const CellRef master) {
  const auto cell = [&](std::string_view name) {
    return fieldValue(arena, vd, master, name);
  };
  const auto real = [&](std::string_view name) -> std::optional<double> {
    const auto c = cell(name);
    return c ? arena.asDouble(*c) : std::nullopt;
  };
  const auto integer =
      [&](std::string_view name) -> std::optional<std::int64_t> {
    const auto c = cell(name);
    return c ? arena.asInt64(*c) : std::nullopt;
  };
  const auto flag = [&](std::string_view name) -> std::optional<bool> {
    const auto c = cell(name);
    return c ? arena.asBool(*c) : std::nullopt;
  };
  const auto text = [&](std::string_view name) {
    return textField(arena, vd, master, name);
  };
  ArbitrationPolicy p;
  const auto strategy = text("strategy");
  const auto clock    = text("clock");
  const auto model    = text("model");
  if (!strategy || !clock || !model) return std::nullopt;
  const auto strategies = {ArbitrationStrategy::Truest,
                           ArbitrationStrategy::Ranked,
                           ArbitrationStrategy::Consensus};
  const auto s          = std::ranges::find_if(
      strategies, [&](auto v) { return strategyName(v) == *strategy; });
  if (s == strategies.end()) return std::nullopt;
  p.strategy        = *s;
  const auto clocks = {ObservationClock::Wall, ObservationClock::ActorMapped};
  const auto c      = std::ranges::find_if(
      clocks, [&](auto v) { return clockName(v) == *clock; });
  if (c == clocks.end()) return std::nullopt;
  p.clock                    = *c;
  p.model                    = *model;
  const auto minConfidence   = real("min_confidence");
  const auto alpha           = real("prior_alpha");
  const auto beta            = real("prior_beta");
  const auto maxAge          = integer("max_age");
  const auto skew            = integer("clock_skew");
  const auto uncertainty     = integer("max_uncertainty");
  const auto alignment       = integer("alignment");
  const auto tolerance       = real("score_tolerance");
  const auto untested        = flag("allow_untested");
  const auto risk            = text("risk");
  const auto riskC           = real("c");
  const auto epsilonW        = real("epsilon_w");
  const auto epsilonFloor    = real("epsilon_floor");
  const auto feedbackHorizon = integer("feedback_horizon");
  const auto altSet          = text("alternative_set");
  const auto continuous      = flag("continuous");
  if (!minConfidence || !alpha || !beta || !maxAge || !skew || !uncertainty ||
      !alignment || !tolerance || !untested || !risk || !epsilonW ||
      !epsilonFloor || !feedbackHorizon || !altSet || !continuous)
    return std::nullopt;
  if (*risk == riskModelName(RiskModel::Mean)) {
    if (riskC) return std::nullopt;
    p.risk = RiskModel::Mean;
  } else if (*risk == riskModelName(RiskModel::Lcb)) {
    if (!riskC) return std::nullopt;
    p.risk = RiskModel::Lcb;
    p.c    = riskC;
  } else {
    return std::nullopt;
  }
  if (*altSet == alternativeSetName(AlternativeSet::Open)) {
    p.alternativeSet = AlternativeSet::Open;
  } else if (*altSet ==
             alternativeSetName(AlternativeSet::FunctionalExhaustive)) {
    p.alternativeSet = AlternativeSet::FunctionalExhaustive;
  } else {
    return std::nullopt;
  }
  p.minConfidence      = *minConfidence;
  p.priorAlpha         = *alpha;
  p.priorBeta          = *beta;
  p.maxAgeMs           = *maxAge;
  p.clockSkewMs        = *skew;
  p.maxUncertaintyMs   = *uncertainty;
  p.decayMs            = integer("decay");
  p.alignmentMs        = *alignment;
  p.scoreTolerance     = *tolerance;
  p.allowUntested      = *untested;
  p.epsilonW           = *epsilonW;
  p.epsilonFloor       = *epsilonFloor;
  p.feedbackHorizonMs  = *feedbackHorizon;
  p.continuous         = *continuous;
  p.clusterTolerance   = real("cluster_tolerance");
  p.frame              = text("frame");
  p.units              = text("units");
  p.minVariance        = real("min_variance");
  p.maxVariance        = real("max_variance");
  p.maxClusterDiameter = real("max_cluster_diameter");
  p.maxSlew            = real("max_slew");
  p.innovation         = real("innovation");
  if (p.model == kOnlineSgdModel) {
    p.eta0             = real("eta0");
    p.lambdaReg        = real("lambda_reg");
    p.weightClip       = real("weight_clip");
    p.featureClip      = real("feature_clip");
    p.warmupLabels     = integer("warmup_labels");
    p.abstainMinLabels = integer("abstain_min_labels");
    p.abstainMargin    = real("abstain_margin");
    p.featureFloor     = real("feature_floor");
    if (const auto feats = cell("features")) {
      std::vector<std::string> names;
      if (const auto first = arena.linked(*feats, vd.grab)) {
        names.push_back(arena.textOf(*first));
        for (const auto e : zigzag::rankAfter(arena, *first, vd.step))
          names.push_back(arena.textOf(e));
      }
      p.features = std::move(names);
    }
  }
  return p;
}

PredicateKey keyOf(const std::string_view name,
                   const UpgradePredicate &predicate) {
  PredicateKey key{.signature = canonicalPredicateSignature(name, predicate),
                   .policy    = std::nullopt};
  if (predicate.epistemicPolicy) key.policy = predicate.epistemicPolicy->policy;
  return key;
}

std::uint64_t keyDigest(const PredicateKey &key) {
  const auto hex      = xanadu::sha256Hex(key.signature);
  std::uint64_t value = 0;
  std::from_chars(hex.data(), hex.data() + 16, value, 16);
  return value;
}

std::optional<TransferRefusal>
checkPredicateKeys(const zigzag::ArenaManifold &arena, const CellRef agent,
                   const OwnedGraphDims &dims, const UpgradeSchema &into,
                   const TransferRoute route) {
  const auto vd = valueDimsOf(dims);
  if (!vd || !dims.epistemic) return std::nullopt;
  const auto refuse = [&](TransferCode code, RefusalDetail detail) {
    return std::optional{
        TransferRefusal::make(code, route, kFailed, std::move(detail))};
  };
  std::vector<std::string> names;
  std::vector<PredicateKey> keys;
  for (const auto &[name, predicate] : into.predicates) {
    names.push_back(name);
    keys.push_back(keyOf(name, predicate));
  }
  const PredicateMatcher matcher(std::move(keys));
  for (const auto predicate : ranked(arena, agent, dims.belief)) {
    const auto name   = arena.textOf(predicate);
    const auto master = arena.linked(predicate, *dims.epistemic);
    const auto was =
        master ? textField(arena, *vd, *master, kPolicyHash) : std::nullopt;
    const auto next = into.predicates.find(name);
    if (next == into.predicates.end()) {
      // A plain predicate is dropped as it always was; one with a policy
      // master holds sources' histories scored under it.
      if (was)
        return refuse(TransferCode::PredicateRemoved,
                      {.subject = name, .saved = was});
      continue;
    }
    const auto now = next->second.epistemicPolicy
                         ? std::optional{next->second.epistemicPolicy->hash}
                         : std::nullopt;
    // A tag change changes the hash too, so the tag is read first: it names
    // the cause where the hash only says that something differs.
    if (was) {
      const auto tag = textField(arena, *vd, *master, kPolicyEncodingField);
      if (tag != std::optional<std::string>{kPolicyEncoding})
        return refuse(TransferCode::PolicyEncodingChanged,
                      {.subject = name,
                       .saved   = tag,
                       .current = std::string(kPolicyEncoding)});
    }
    // A source's history was judged under its policy; a resume under another
    // would score it by rules it was never checked against.
    if (was != now)
      return refuse(TransferCode::PolicyChanged,
                    {.subject = name, .saved = was, .current = now});
    if (!was) continue;
    // The hash is only a claim until the typed cells it summarises agree.
    auto decoded = decodePolicy(arena, *vd, *master);
    if (!decoded || policyHash(*decoded) != *was)
      return refuse(TransferCode::StateInconsistent, {.subject = name});
    const auto domain    = textField(arena, *vd, *master, kPolicyDomain);
    const auto epochCell = fieldValue(arena, *vd, *master, kPolicyGroupEpoch);
    const auto epoch     = epochCell ? arena.asInt64(*epochCell) : std::nullopt;
    const auto groupsCell = fieldValue(arena, *vd, *master, kPolicyGroups);
    if (!domain || domain->empty() || !epoch || *epoch < 0 || !groupsCell ||
        arena.textOf(*groupsCell) != kListContent)
      return refuse(TransferCode::StateInconsistent, {.subject = name});
    const PredicateKey saved{
        .signature =
            textField(arena, *vd, *master, kPolicySignature).value_or(""),
        .policy = std::move(decoded)};
    const auto expected = keyOf(name, next->second);
    if (matcher.find(saved)) continue;
    if (saved.policy != expected.policy)
      return refuse(TransferCode::PolicyChanged,
                    {.subject = name, .saved = was, .current = now});
    return refuse(TransferCode::PredicateIncompatible,
                  {.subject = name,
                   .saved   = saved.signature.empty()
                                  ? std::nullopt
                                  : std::optional{saved.signature},
                   .current = expected.signature});
  }
  return std::nullopt;
}

// -- Plan
// ----------------------------------------------------------------------

namespace {

/// Bytes of the distinct texts of the cells a plan will copy.
std::uint64_t distinctTextBytes(const zigzag::ArenaManifold &arena,
                                const ValueDims &vd, const OwnedGraphDims &dims,
                                const TranslationPlan &plan) {
  std::unordered_set<CellRef> seen;
  std::unordered_set<std::string> texts;
  std::vector<CellRef> stack;
  const auto admit = [&](CellRef cell) {
    if (seen.insert(cell).second) stack.push_back(cell);
  };
  for (const auto &profile : plan.profiles) {
    admit(profile.cell);
    for (const auto view : profile.views) admit(view);
  }
  for (const auto &calib : plan.calibrations) admit(calib.cell);
  for (const auto &pg : plan.predicateGroups) {
    if (pg.groupEpoch != 0) texts.insert(std::to_string(pg.groupEpoch));
    for (const auto &g : pg.groups) admit(g.cell);
  }
  for (const auto &record : plan.records) admit(record.cell);
  for (const auto record : plan.agentRecords) admit(record);
  const std::array<std::optional<DimRef>, 4> reach{vd.vars, vd.values,
                                                   dims.grab, dims.step};
  while (!stack.empty()) {
    const auto cell = stack.back();
    stack.pop_back();
    // Every cell's text, typed or not: the copier interns each one, and a
    // checkpoint leaves a number its text (S-3).
    texts.insert(arena.textOf(cell));
    for (const auto &dim : reach)
      if (dim)
        if (const auto next = arena.linked(cell, *dim)) admit(*next);
  }
  if (!plan.ml7Epochs.empty()) {
    for (const std::string_view lit :
         {kCalibRecordName, kEpistemicPolicyRecordName, kListContent,
          kCalibPrincipal, kCalibPredicate, kCalibDomain,
          kCalibCalibrationEpoch, kCalibModelEpoch, kCalibFeatureSchema,
          kCalibKeyHash, kCalibPolicyView, kCalibAlpha, kCalibBeta,
          kCalibLabelCount, kCalibNextOrdinal, kCalibLedgerCells,
          kCalibCountedCodesVersion, kCalibLedger})
      texts.emplace(lit);
    for (const auto &ml7 : plan.ml7Epochs) texts.insert(ml7.keyHash);
  }
  std::uint64_t bytes = 0;
  for (const auto &text : texts) bytes += text.size();
  return bytes;
}

/// The entries of the list @p owner's field @p name holds, or none.
std::vector<CellRef> listEntries(const zigzag::ArenaManifold &arena,
                                 const ValueDims &vd,
                                 const OwnedGraphDims &dims, CellRef owner,
                                 std::string_view name) {
  std::vector<CellRef> out;
  const auto list = fieldValue(arena, vd, owner, name);
  if (!list || !dims.grab) return out;
  const auto first = arena.linked(*list, *dims.grab);
  if (!first) return out;
  out.push_back(*first);
  if (dims.step)
    for (const auto e : zigzag::rankAfter(arena, *first, *dims.step)) {
      // A ring stops at its first repeat, as the clone chains do.
      if (std::ranges::contains(out, e)) break;
      out.push_back(e);
    }
  return out;
}

/// The profile's own values against what the routines that write them can
/// produce. A checkpoint is host-trusted, but a crafted or stale image must
/// not hand the executor a reserve, a weight or an operator reason it could
/// not have minted (S-2). Authenticity is not decidable here (a reason
/// carries no signature); shape is.
std::optional<TransferRefusal>
checkProfileValues(const zigzag::ArenaManifold &arena, const ValueDims &vd,
                   const OwnedGraphDims &dims, CellRef profile,
                   const PlanRequest &q) {
  const auto bad = [&](std::string_view field,
                       std::optional<std::uint64_t> saved = std::nullopt,
                       std::optional<std::uint64_t> limit = std::nullopt) {
    return std::optional{TransferRefusal::make(
        TransferCode::StateInconsistent, q.route, kFailed,
        {.subject = std::string(field), .savedCount = saved, .limit = limit})};
  };
  const auto value = [&](std::string_view field) {
    return fieldValue(arena, vd, profile, field);
  };
  for (const auto field :
       {kProfileIncarnation, kProfileResetEpoch, kProfileActionSeq,
        kProfileFaultSeq, kProfileReportFloor}) {
    const auto cell = value(field);
    if (!cell) continue;
    const auto n = arena.asInt64(*cell);
    if (!n || *n < 0) return bad(field);
  }
  for (const auto field : {kProfileHealthWeight, kProfileHealthRefusedWeight,
                           kProfileGateRejectedFast, kProfileGateEventsFast,
                           kProfileGateRejectedSlow, kProfileGateEventsSlow}) {
    const auto cell = value(field);
    if (!cell) continue;
    // A weight or gate counter starts at +0.0 and only adds non-negative terms.
    const auto w = arena.asDouble(*cell);
    if (!w || !std::isfinite(*w) || *w < 0.0) return bad(field);
  }
  const auto reasons = listEntries(arena, vd, dims, profile, kProfileReasons);
  const auto actions = listEntries(arena, vd, dims, profile, kProfileActions);
  if (std::cmp_greater(actions.size(), q.healthActions))
    return bad(kProfileActions, actions.size(),
               static_cast<std::uint64_t>(q.healthActions));
  const auto text = [&](CellRef entry, std::string_view field) {
    const auto cell = fieldValue(arena, vd, entry, field);
    return cell ? std::optional{arena.textOf(*cell)} : std::nullopt;
  };
  std::int64_t opCount  = 0;
  std::int64_t devCount = 0;
  std::int64_t evCount  = 0;
  for (const auto entry : reasons) {
    const auto origin = text(entry, kReasonOrigin);
    const auto kind   = text(entry, kReasonKind);
    if (!kind || (*kind != kReasonKindDegraded && *kind != kReasonKindSuspect))
      return bad(kReasonKind);
    if (const auto frz = fieldValue(arena, vd, entry, kReasonFreeze)) {
      if (!arena.asBool(*frz)) return bad(kReasonFreeze);
    }
    if (origin == kReasonOriginOperator) {
      // Only a degrade mints an operator reason, and it records the grant
      // and the issuer's token that authorised it.
      const auto issuer = text(entry, kReasonIssuer);
      const auto grant  = text(entry, kReasonGrant);
      if (*kind != kReasonKindDegraded || !issuer || !isToken(*issuer) ||
          !grant || grant->empty())
        return bad(kReasonOrigin);
      ++opCount;
    } else if (origin == kReasonOriginDevice) {
      ++devCount;
    } else if (origin == kReasonOriginEvidence) {
      ++evCount;
    } else {
      return bad(kReasonOrigin);
    }
  }
  const auto opLimit = std::max<std::int64_t>(0, q.healthReasons - 1);
  if (opCount > opLimit)
    return bad(kProfileReasons, static_cast<std::uint64_t>(opCount),
               static_cast<std::uint64_t>(opLimit));
  if (devCount > q.healthDeviceReasons)
    return bad(kProfileReasons, static_cast<std::uint64_t>(devCount),
               static_cast<std::uint64_t>(q.healthDeviceReasons));
  if (evCount > q.healthEvidenceReasons)
    return bad(kProfileReasons, static_cast<std::uint64_t>(evCount),
               static_cast<std::uint64_t>(q.healthEvidenceReasons));
  if (const auto cell = value(kProfileHealthCells)) {
    // The estimator writes exactly this after every committed action, and
    // the reserve is `healthBound - health_cells`: anything else either
    // hides the bound or overflows the subtraction.
    const auto expected =
        healthCellsOf(static_cast<std::int64_t>(reasons.size()),
                      static_cast<std::int64_t>(actions.size()));
    const auto held = arena.asInt64(*cell);
    if (!held || *held != expected)
      return bad(kProfileHealthCells, std::nullopt,
                 static_cast<std::uint64_t>(expected));
  }
  return std::nullopt;
}

} // namespace

std::expected<TranslationPlan, TransferRefusal>
planTranslation(const PlanRequest &q) {
  const auto &arena = q.from;
  const auto &dims  = q.fromDims;
  const auto refuse = [&](TransferCode code, RefusalDetail detail,
                          ActorError actor = kFailed) {
    return std::unexpected(
        TransferRefusal::make(code, q.route, actor, std::move(detail)));
  };
  const auto probe = probeEpistemicState(arena, q.fromAgent, dims);
  if (probe.populated && probe.shape && !q.registry.translates(*probe.shape))
    return refuse(TransferCode::NoTranslator,
                  {.subject    = "d.trust",
                   .savedCount = static_cast<std::uint64_t>(*probe.shape)});
  if (auto refused =
          checkPredicateKeys(arena, q.fromAgent, dims, q.intoSchema, q.route))
    return std::unexpected(std::move(*refused));

  TranslationPlan plan;
  const auto vd = valueDimsOf(dims);
  if (!vd) return plan;
  auto agentRecords = agentRankRecords(arena, q.fromAgent, dims, q.route);
  if (!agentRecords) return std::unexpected(std::move(agentRecords.error()));
  plan.agentRecords = std::move(*agentRecords);

  const auto checkDims = [&](CellRef cell) -> std::optional<std::string> {
    for (const auto &link : arena.dimensionsOf(cell)) {
      auto name = arena.textOf(link.dim);
      if (!ownsDimension(name)) return name;
    }
    return std::nullopt;
  };
  struct PolicyViewInfo {
    std::string predicate;
    std::size_t order{0};
  };
  std::unordered_map<CellRef, PolicyViewInfo> oldPolicyViews;
  for (const auto predicate : ranked(arena, q.fromAgent, dims.belief)) {
    if (!dims.epistemic) continue;
    const auto master = arena.linked(predicate, *dims.epistemic);
    if (!master) continue;
    const auto predName = arena.textOf(predicate);
    std::size_t order   = 0;
    for (auto pv = dims.clone ? arena.linked(*master, *dims.clone)
                              : std::nullopt;
         pv; pv  = arena.linked(*pv, *dims.clone)) {
      if (!oldPolicyViews.emplace(*pv, PolicyViewInfo{predName, order++})
               .second)
        return refuse(TransferCode::StateInconsistent,
                      {.subject = std::string(kCalibPolicyView)});
    }
  }

  struct CalibGroupKey {
    std::string principal;
    std::string predicate;
    std::string domain;
    std::int64_t calibrationEpoch;
    std::int64_t featureSchema;
    auto operator<=>(const CalibGroupKey &) const = default;
  };
  struct CalibHead {
    CellRef profile{};
    std::int64_t modelEpoch{-1};
    std::int64_t countedCodesVersion{0};
  };
  std::map<CalibGroupKey, CalibHead> calibHeads;
  std::int64_t totalLedgerEntries = 0;

  std::unordered_set<CellRef> views;
  std::unordered_map<CellRef, std::string> viewProfile;
  for (const auto profile : ranked(arena, q.fromAgent, dims.trust)) {
    const auto token = arena.textOf(profile);
    if (!isToken(token))
      return refuse(TransferCode::StateInconsistent,
                    {.subject = subjectFor("profile", token)});
    if (const auto stray = checkDims(profile))
      return refuse(TransferCode::UnregisteredOwnedStructure,
                    {.subject = *stray});
    bool retired = false;
    for (const auto &[name, value] : fieldsOf(arena, *vd, profile)) {
      const auto field = arena.textOf(name);
      if (!ownsProfileField(field))
        return refuse(TransferCode::UnregisteredOwnedStructure,
                      {.subject = field});
      if (field == kProfileRetired && value)
        retired = arena.asBool(*value).value_or(false);
    }
    const auto missing = [&](std::string_view field) {
      return refuse(TransferCode::ReplayStateUnavailable,
                    {.subject = token, .saved = std::string(field)});
    };
    if (!fieldValue(arena, *vd, profile, kProfileIncarnation))
      return missing(kProfileIncarnation);
    if (auto refused = checkProfileValues(arena, *vd, dims, profile, q))
      return std::unexpected(std::move(*refused));
    // A retired principal's tombstone keeps its floor and clears the rest.
    for (const auto field : {kProfileStreams, kProfileDedup})
      if (!retired && !fieldValue(arena, *vd, profile, field))
        return missing(field);
    if (const auto dedup = fieldValue(arena, *vd, profile, kProfileDedup)) {
      if (const auto first =
              dims.grab ? arena.linked(*dedup, *dims.grab) : std::nullopt) {
        const auto check = [&](CellRef entry) {
          return fieldValue(arena, *vd, entry, kObsIncarnation) &&
                 fieldValue(arena, *vd, entry, kObsEventId) &&
                 fieldValue(arena, *vd, entry, kObsDigest);
        };
        if (!check(*first)) return missing(kProfileDedup);
        if (dims.step)
          for (const auto entry : zigzag::rankAfter(arena, *first, *dims.step))
            if (!check(entry)) return missing(kProfileDedup);
      }
    }
    TranslationPlan::Profile entry{.cell = profile, .views = {}};
    for (auto v = dims.clone ? arena.linked(profile, *dims.clone)
                             : std::nullopt;
         v; v   = arena.linked(*v, *dims.clone)) {
      if (!views.insert(*v).second)
        return refuse(TransferCode::StateInconsistent, {.subject = token});
      viewProfile.emplace(*v, token);
      entry.views.push_back(*v);
    }
    plan.profiles.push_back(std::move(entry));

    for (const auto calib : ranked(arena, profile, dims.epistemic)) {
      if (arena.textOf(calib) != kCalibRecordName)
        return refuse(TransferCode::StateInconsistent,
                      {.subject = std::string(kCalibRecordName)});
      if (const auto stray = checkDims(calib))
        return refuse(TransferCode::UnregisteredOwnedStructure,
                      {.subject = *stray});
      for (const auto &[name, value] : fieldsOf(arena, *vd, calib)) {
        const auto field = arena.textOf(name);
        if (!ownsCalibField(field))
          return refuse(TransferCode::UnregisteredOwnedStructure,
                        {.subject = field});
      }
      const auto badCalib = [&](std::string_view subject) {
        return refuse(TransferCode::StateInconsistent,
                      {.subject = std::string(subject)});
      };
      const auto calPrincipal = textField(arena, *vd, calib, kCalibPrincipal);
      const auto calPred      = textField(arena, *vd, calib, kCalibPredicate);
      const auto calDom       = textField(arena, *vd, calib, kCalibDomain);
      const auto calHash      = textField(arena, *vd, calib, kCalibKeyHash);
      if (!calPrincipal || *calPrincipal != token || !calPred ||
          calPred->empty() || !calDom || calDom->empty() || !calHash)
        return badCalib(kCalibRecordName);
      const auto reqInt =
          [&](std::string_view f) -> std::optional<std::int64_t> {
        const auto c = fieldValue(arena, *vd, calib, f);
        if (!c) return std::nullopt;
        const auto v = arena.asInt64(*c);
        return (v && *v >= 0) ? v : std::nullopt;
      };
      const auto calEp   = reqInt(kCalibCalibrationEpoch);
      const auto modEp   = reqInt(kCalibModelEpoch);
      const auto featSch = reqInt(kCalibFeatureSchema);
      const auto lblCnt  = reqInt(kCalibLabelCount);
      const auto nxtOrd  = reqInt(kCalibNextOrdinal);
      const auto ledCls  = reqInt(kCalibLedgerCells);
      const auto codVer  = reqInt(kCalibCountedCodesVersion);
      if (!calEp || !modEp || !featSch || !lblCnt || !nxtOrd || !ledCls ||
          !codVer)
        return badCalib(kCalibRecordName);
      for (const auto f : {kCalibAlpha, kCalibBeta}) {
        const auto c = fieldValue(arena, *vd, calib, f);
        const auto d = c ? arena.asDouble(*c) : std::nullopt;
        if (!d || !std::isfinite(*d) || !(*d > 0.0)) return badCalib(f);
      }
      for (const auto f : {kCalibGateRejected, kCalibGateEvents}) {
        const auto c = fieldValue(arena, *vd, calib, f);
        if (!c) continue;
        const auto d = arena.asDouble(*c);
        if (!d || !std::isfinite(*d) || *d < 0.0) return badCalib(f);
      }
      const auto led = fieldValue(arena, *vd, calib, kCalibLedger);
      if (!led || arena.textOf(*led) != kListContent)
        return badCalib(kCalibLedger);
      {
        const auto ledgerItems =
            listEntries(arena, *vd, dims, calib, kCalibLedger);
        if (std::cmp_not_equal(ledgerItems.size(), *lblCnt))
          return badCalib(kCalibLabelCount);
        std::int64_t prevOrd       = -1;
        std::int64_t computedCells = 0;
        std::unordered_set<std::string> seenObs, seenEff;
        for (const auto entry : ledgerItems) {
          if (arena.textOf(entry) != kLedgerEntryRecordName)
            return badCalib(kCalibLedger);
          if (const auto stray = checkDims(entry))
            return refuse(TransferCode::UnregisteredOwnedStructure,
                          {.subject = *stray});
          const auto eFields = fieldsOf(arena, *vd, entry);
          for (const auto &[fn, fv] : eFields) {
            const auto field = arena.textOf(fn);
            if (!ownsLedgerField(field))
              return refuse(TransferCode::UnregisteredOwnedStructure,
                            {.subject = field});
            if (!fv) return badCalib(field);
          }
          const auto eObsId  = textField(arena, *vd, entry, kLedgerTargetObsId);
          const auto eEffId  = textField(arena, *vd, entry, kLedgerEffectiveId);
          const auto eEvRef  = textField(arena, *vd, entry, kLedgerEvidenceRef);
          const auto ePredId = textField(arena, *vd, entry, kLedgerPredecessor);
          if (!eObsId || eObsId->empty() || !seenObs.insert(*eObsId).second ||
              !eEffId || eEffId->empty() || !seenEff.insert(*eEffId).second ||
              !eEvRef || eEvRef->empty())
            return badCalib(kCalibLedger);
          if (ePredId && ePredId->empty()) return badCalib(kLedgerPredecessor);
          const auto eInt =
              [&](std::string_view fn) -> std::optional<std::int64_t> {
            const auto c = fieldValue(arena, *vd, entry, fn);
            return c ? arena.asInt64(*c) : std::nullopt;
          };
          const auto eVer = eInt(kLedgerTargetVersion);
          const auto eCal = eInt(kLedgerCalibrationEpoch);
          const auto eMod = eInt(kLedgerModelEpoch);
          const auto eSch = eInt(kLedgerFeatureSchema);
          const auto eY   = eInt(kLedgerY);
          const auto eOrd = eInt(kLedgerOrdinal);
          if (!eVer || *eVer < 1 || !eCal || *eCal != *calEp || !eMod ||
              *eMod != *modEp || !eSch || *eSch != *featSch || !eY ||
              (*eY != 0 && *eY != 1) || !eOrd || *eOrd <= prevOrd ||
              *eOrd >= *nxtOrd)
            return badCalib(kCalibLedger);
          prevOrd       = *eOrd;
          const auto qC = fieldValue(arena, *vd, entry, kLedgerQ);
          const auto qD = qC ? arena.asDouble(*qC) : std::nullopt;
          if (!qD || !std::isfinite(*qD) || !(*qD > 0.0) || *qD > 1.0)
            return badCalib(kLedgerQ);
          std::int64_t featCells = 0;
          if (const auto feats =
                  fieldValue(arena, *vd, entry, kLedgerFeatures)) {
            if (arena.textOf(*feats) != kListContent)
              return badCalib(kLedgerFeatures);
            for (const auto fe :
                 listEntries(arena, *vd, dims, entry, kLedgerFeatures)) {
              const auto fd = arena.asDouble(fe);
              if (!fd || !std::isfinite(*fd)) return badCalib(kLedgerFeatures);
              ++featCells;
            }
          }
          computedCells +=
              1 + static_cast<std::int64_t>(eFields.size()) * 2 + featCells;
        }
        if (computedCells != *ledCls) return badCalib(kCalibLedgerCells);
        totalLedgerEntries += *lblCnt;
      }
      const auto pv   = fieldValue(arena, *vd, calib, kCalibPolicyView);
      const auto pvIt = pv ? oldPolicyViews.find(*pv) : oldPolicyViews.end();
      if (pvIt == oldPolicyViews.end() || pvIt->second.predicate != *calPred)
        return badCalib(kCalibPolicyView);

      plan.calibrations.push_back({.cell       = calib,
                                   .profile    = profile,
                                   .policyView = *pv,
                                   .predicate  = *calPred,
                                   .viewOrder  = pvIt->second.order});
      const CalibGroupKey gk{.principal        = *calPrincipal,
                             .predicate        = *calPred,
                             .domain           = *calDom,
                             .calibrationEpoch = *calEp,
                             .featureSchema    = *featSch};
      auto &head = calibHeads[gk];
      if (*modEp > head.modelEpoch) {
        head = {.profile             = profile,
                .modelEpoch          = *modEp,
                .countedCodesVersion = *codVer};
      }
    }
  }
  {
    std::int64_t recordedGlobalEntries = 0;
    for (const auto rec : plan.agentRecords) {
      if (arena.textOf(rec) == kLedgerCounterRecordName) {
        if (const auto c = fieldValue(arena, *vd, rec, kLedgerCounterField))
          recordedGlobalEntries = arena.asInt64(*c).value_or(0);
      }
    }
    if (recordedGlobalEntries != totalLedgerEntries)
      return refuse(TransferCode::StateInconsistent,
                    {.subject = std::string(kLedgerCounterRecordName)});
  }

  for (const auto &[gk, head] : calibHeads) {
    const auto predIt = q.intoSchema.predicates.find(gk.predicate);
    if (predIt == q.intoSchema.predicates.end() ||
        !predIt->second.epistemicPolicy)
      continue;
    const auto &policy = predIt->second.epistemicPolicy->policy;
    if (!policy.features ||
        !std::ranges::contains(*policy.features,
                               std::string{"health_fraction"}))
      continue;
    if (head.countedCodesVersion == kHealthRefusalCodesVersion) continue;
    const auto nextEpoch = head.modelEpoch + 1;
    plan.ml7Epochs.push_back(
        {.profile          = head.profile,
         .principal        = gk.principal,
         .predicate        = gk.predicate,
         .domain           = gk.domain,
         .calibrationEpoch = gk.calibrationEpoch,
         .modelEpoch       = nextEpoch,
         .featureSchema    = gk.featureSchema,
         .priorAlpha       = policy.priorAlpha,
         .priorBeta        = policy.priorBeta,
         .keyHash = calibrationKeyHash(gk.principal, gk.predicate, gk.domain,
                                       gk.calibrationEpoch, nextEpoch,
                                       gk.featureSchema)});
  }

  const auto addRecords =
      [&](CellRef anchor, std::optional<DimRef> rankDim,
          bool underCalib) -> std::optional<TransferRefusal> {
    for (const auto record : ranked(arena, anchor, rankDim)) {
      if (const auto stray = checkDims(record))
        return TransferRefusal::make(TransferCode::UnregisteredOwnedStructure,
                                     q.route, kFailed, {.subject = *stray});
      for (const auto &[name, value] : fieldsOf(arena, *vd, record)) {
        const auto field = arena.textOf(name);
        if (!ownsRecordField(field))
          return TransferRefusal::make(TransferCode::UnregisteredOwnedStructure,
                                       q.route, kFailed, {.subject = field});
      }
      if (const auto ver =
              fieldValue(arena, *vd, record, kObsCountedCodesVersion)) {
        const auto n = arena.asInt64(*ver);
        if (!n || *n < 0)
          return TransferRefusal::make(
              TransferCode::StateInconsistent, q.route, kFailed,
              {.subject = std::string(kObsCountedCodesVersion)});
      }
      if (const auto frz = fieldValue(arena, *vd, record, kObsFrozen)) {
        if (!arena.asBool(*frz))
          return TransferRefusal::make(TransferCode::StateInconsistent, q.route,
                                       kFailed,
                                       {.subject = std::string(kObsFrozen)});
      }
      // A record cannot exist without its profile: its `profile` field's value
      // is the clone occurrence on that profile's chain.
      const auto view = fieldValue(arena, *vd, record, kObsProfile);
      if (!view || !views.contains(*view))
        return TransferRefusal::make(
            TransferCode::StateInconsistent, q.route, kFailed,
            {.subject = subjectFor("anchor", arena.textOf(anchor))});
      plan.records.push_back(
          {.cell = record, .anchor = anchor, .underCalib = underCalib});
    }
    return std::nullopt;
  };
  for (const auto &calib : plan.calibrations)
    if (auto refused = addRecords(calib.cell, dims.trust, true))
      return std::unexpected(std::move(*refused));
  // Every support's history and dependence groups on an arbitrated predicate:
  // the predicate heads its policy master on `d.epistemic`, which only
  // arbitration mints.
  for (const auto predicate : ranked(arena, q.fromAgent, dims.belief)) {
    if (!dims.epistemic) continue;
    const auto master = arena.linked(predicate, *dims.epistemic);
    if (!master) continue;
    const auto predName  = arena.textOf(predicate);
    const auto masterDom = textField(arena, *vd, *master, kPolicyDomain);
    const auto epCell    = fieldValue(arena, *vd, *master, kPolicyGroupEpoch);
    const auto masterEp  = epCell ? arena.asInt64(*epCell) : std::nullopt;
    const auto groupCells =
        listEntries(arena, *vd, dims, *master, kPolicyGroups);
    if (!masterDom || masterDom->empty() || !masterEp || *masterEp < 0 ||
        (*masterEp == 0 && !groupCells.empty()))
      return refuse(TransferCode::StateInconsistent,
                    {.subject = std::string(kPolicyGroups)});
    if (*masterEp != 0 || !groupCells.empty()) {
      TranslationPlan::PredicateGroups pg{
          .predicate = predName, .groupEpoch = *masterEp, .groups = {}};
      std::unordered_set<std::string> seenIds;
      std::unordered_set<std::string> seenMembers;
      std::optional<std::string> prevId;
      const auto badGroup = [&](std::string_view subject) {
        return refuse(TransferCode::StateInconsistent,
                      {.subject = std::string(subject)});
      };
      for (const auto g : groupCells) {
        if (arena.textOf(g) != kGroupRecordName)
          return badGroup(kGroupRecordName);
        if (const auto stray = checkDims(g))
          return refuse(TransferCode::UnregisteredOwnedStructure,
                        {.subject = *stray});
        for (const auto &[fn, fv] : fieldsOf(arena, *vd, g)) {
          const auto field = arena.textOf(fn);
          if (!ownsGroupField(field))
            return refuse(TransferCode::UnregisteredOwnedStructure,
                          {.subject = field});
          if (!fv) return badGroup(field);
        }
        const auto gId     = textField(arena, *vd, g, kGroupId);
        const auto gDom    = textField(arena, *vd, g, kGroupDomain);
        const auto gEpC    = fieldValue(arena, *vd, g, kGroupEpoch);
        const auto gEp     = gEpC ? arena.asInt64(*gEpC) : std::nullopt;
        const auto gRhoC   = fieldValue(arena, *vd, g, kGroupRho);
        const auto gRho    = gRhoC ? arena.asDouble(*gRhoC) : std::nullopt;
        const auto gIssuer = textField(arena, *vd, g, kGroupAuditIssuer);
        const auto gGrant  = textField(arena, *vd, g, kGroupAuditGrant);
        const auto gSeqC   = fieldValue(arena, *vd, g, kGroupAuditSeq);
        const auto gSeq    = gSeqC ? arena.asInt64(*gSeqC) : std::nullopt;
        if (!gId || gId->empty() || !seenIds.insert(*gId).second ||
            (prevId && !(*prevId < *gId)))
          return badGroup(kGroupId);
        prevId = *gId;
        if (!gDom || *gDom != *masterDom) return badGroup(kGroupDomain);
        if (!gEp || *gEp != *masterEp) return badGroup(kGroupEpoch);
        if (!gRho || !std::isfinite(*gRho) || *gRho < 0.0 || *gRho > 1.0)
          return badGroup(kGroupRho);
        if (!gIssuer || !isToken(*gIssuer)) return badGroup(kGroupAuditIssuer);
        if (!gGrant || gGrant->empty()) return badGroup(kGroupAuditGrant);
        if (!gSeq || *gSeq < 0) return badGroup(kGroupAuditSeq);
        if (const auto wC = fieldValue(arena, *vd, g, kGroupAuditWall)) {
          const auto w = arena.asDouble(*wC);
          if (!w || !std::isfinite(*w)) return badGroup(kGroupAuditWall);
        }
        const auto memHead = fieldValue(arena, *vd, g, kGroupMembers);
        if (!memHead || arena.textOf(*memHead) != kListContent)
          return badGroup(kGroupMembers);
        auto members = listEntries(arena, *vd, dims, g, kGroupMembers);
        if (members.empty()) return badGroup(kGroupMembers);
        for (const auto m : members) {
          const auto vpIt = viewProfile.find(m);
          if (vpIt == viewProfile.end() || arena.textOf(m) != vpIt->second ||
              !seenMembers.insert(vpIt->second).second)
            return badGroup(kGroupMembers);
        }
        pg.groups.push_back({.cell = g, .members = std::move(members)});
      }
      plan.predicateGroups.push_back(std::move(pg));
    }
    for (const auto clause : ranked(arena, predicate, dims.clause))
      for (const auto support : ranked(arena, clause, dims.source))
        if (auto refused = addRecords(support, dims.epistemic, false))
          return std::unexpected(std::move(*refused));
  }

  plan.copiedCells = countOwnedCells(
      arena, q.fromAgent, dims, std::numeric_limits<std::size_t>::max() - 1);
  plan.cells =
      plan.copiedCells +
      plan.ml7Epochs.size() * static_cast<std::uint64_t>(kCalibBaseCells);
  plan.work = plan.cells * kTransferWorkPerCell;
  if (q.allowance) {
    const auto &allow  = *q.allowance;
    const auto ceiling = allow.epistemicCells;
    // The same sixteenth of headroom that lets an isolate land on a full arena.
    const auto allowed = ceiling + ceiling / kHeadroomDivisor;
    const auto peak    = [&](std::uint64_t limit) {
      return refuse(TransferCode::PeakCopyBudget,
                       {.savedCount = plan.cells, .limit = limit},
                       ActorError::ResourceLimit);
    };
    if (plan.cells > allowed) return peak(allowed);
    if (allow.grant) {
      if (plan.cells > allow.grant->maxCells)
        return peak(allow.grant->maxCells);
      if (allow.grant->maxBytes) {
        // The new arena interns each distinct text once; a graph whose
        // distinct texts exceed the scratch an upgrade grant allows cannot be
        // copied however few cells it has.
        const auto bytes =
            distinctTextBytes(arena, *vd, dims, plan) + q.fixedBytes;
        if (bytes > *allow.grant->maxBytes)
          return refuse(TransferCode::PeakCopyBudget,
                        {.subject    = "scratch bytes",
                         .savedCount = bytes,
                         .limit      = *allow.grant->maxBytes},
                        ActorError::ResourceLimit);
      }
      const auto needed = plan.work + q.fixedWork;
      if (needed > allow.grant->instructions)
        return refuse(
            TransferCode::WorkBudget,
            {.savedCount = needed, .limit = allow.grant->instructions},
            ActorError::ResourceLimit);
    }
  }
  return plan;
}

// -- Apply
// ---------------------------------------------------------------------

namespace {

/// Thrown inside the passes and turned into the returned refusal at the edge,
/// so a pass reads as straight-line code.
struct Refused {
  TransferRefusal refusal;
};

class Copier {
public:
  Copier(const PlanRequest &plan, const ApplyRequest &apply)
      : from_(plan.from), into_(apply.into), map_(apply.map), work_(apply.work),
        route_(plan.route), dims_(plan.fromDims), to_(apply.intoDims) {
    fvd_ = *valueDimsOf(dims_);
    const std::array<std::pair<std::optional<DimRef>, DimRef>, 4> value{
        {{dims_.vars, to_.vars},
         {dims_.values, to_.values},
         {dims_.grab, to_.grab},
         {dims_.step, to_.step}}};
    // A dimension the saved graph never links along is absent, and the
    // fallback in `fvd_` must not make it look like `vars`.
    for (const auto &[was, now] : value)
      if (was) pairs_.emplace_back(*was, now);
    ivd_ = ValueDims{.vars   = to_.vars,
                     .values = to_.values,
                     .grab   = to_.grab,
                     .step   = to_.step};
  }

  [[noreturn]] void inconsistent(std::string_view subject,
                                 std::optional<std::uint64_t> copied  = {},
                                 std::optional<std::uint64_t> planned = {}) {
    throw Refused{TransferRefusal::make(TransferCode::StateInconsistent, route_,
                                        kFailed,
                                        {.subject      = std::string(subject),
                                         .savedCount   = copied,
                                         .currentCount = planned})};
  }

  void charge(std::uint64_t amount = 1) {
    if (amount > work_)
      throw Refused{TransferRefusal::make(
          TransferCode::WorkBudget, route_, ActorError::ResourceLimit,
          {.savedCount = charges_ + amount, .limit = charges_ + work_})};
    work_ -= amount;
    charges_ += amount;
    into_.consumeWork();
  }

  /// One cell with the content and the stored value bits of @p old; links are
  /// not touched. The stored bits move as they are, so `-0.0` stays `-0.0`.
  CellRef copyCell(CellRef old) {
    charge();
    // The arena's own limits throw an untyped error mid-copy; the plan
    // already counted both, so meeting one here is a budget the caller's
    // copiers shared, and it is named as the plan would have named it (S-3).
    if (into_.remainingCellAllowance() == 0)
      throw Refused{TransferRefusal::make(TransferCode::PeakCopyBudget, route_,
                                          ActorError::ResourceLimit,
                                          {.subject = "cells"})};
    const auto made = into_.makeCell();
    // One scratch span per distinct text: field names repeat in every record,
    // and an upgrade grant allows the new arena at most 32 KiB of scratch.
    auto text = from_.textOf(old);
    auto span = spans_.find(text);
    if (span == spans_.end()) {
      if (const auto left = into_.remainingScratchBytes();
          left && text.size() > *left)
        throw Refused{TransferRefusal::make(TransferCode::PeakCopyBudget,
                                            route_, ActorError::ResourceLimit,
                                            {.subject    = "scratch bytes",
                                             .savedCount = text.size(),
                                             .limit      = *left})};
      auto interned = into_.intern(text);
      span          = spans_.emplace(std::move(text), interned).first;
    }
    const std::array one{span->second};
    zigzag::expectWritten(into_.setContent(made, one));
    const auto kind = from_.valueKindOf(old);
    if (kind == xanadu::ValueKind::OpHandle ||
        kind == xanadu::ValueKind::ForeignOpHandle ||
        kind == xanadu::ValueKind::ExternRef)
      inconsistent("value handle");
    if (kind != xanadu::ValueKind::None) {
      const auto slot = from_.slot(old);
      if (!slot) inconsistent("cell slot");
      zigzag::expectWritten(into_.setValueBits(made, kind, slot->valueBits));
    }
    map_.insert_or_assign(old, made);
    made_.emplace_back(old, made);
    return made;
  }

  /// @p root and everything it reaches along the four value dimensions. A cell
  /// already in the map (a clone occurrence mapped by pass 1, a cell the caller
  /// copied) is linked to and not entered.
  CellRef copyGraph(CellRef root) {
    if (const auto done = map_.find(root); done != map_.end())
      return done->second;
    std::vector<CellRef> order{root};
    copyCell(root);
    for (std::size_t i = 0; i < order.size(); ++i)
      for (const auto &[dim, unused] : pairs_) {
        (void)unused;
        charge();
        if (const auto next = from_.linked(order[i], dim);
            next && !map_.contains(*next)) {
          copyCell(*next);
          order.push_back(*next);
        }
      }
    for (const auto cell : order)
      for (const auto &[was, now] : pairs_) {
        charge();
        if (const auto next = from_.linked(cell, was)) {
          const auto found = map_.find(*next);
          if (found == map_.end()) inconsistent("value edge");
          zigzag::expectWritten(
              into_.link(map_.at(cell), now, DimVector::POS, found->second));
        }
      }
    return map_.at(root);
  }

  void run(const TranslationPlan &plan) {
    const auto start = made_.size();
    // Pass 0: the agent's own records, after the header the new program
    // minted, so a device's audience survives the move.
    for (const auto record : plan.agentRecords)
      appendToRank(into_, intoAgent(), to_.epistemic, copyGraph(record));
    // Pass 1: profiles, their fields and their clone chains.
    for (const auto &profile : plan.profiles) {
      const auto fresh = copyCell(profile.cell);
      auto previous    = fresh;
      for (const auto view : profile.views) {
        const auto copy = copyCell(view);
        zigzag::expectWritten(
            into_.link(previous, to_.clone, DimVector::POS, copy));
        previous = copy;
      }
      // The name cells are copied, not re-minted by setField, so the map
      // holds every cell of the profile and pass 3 can see each edge.
      for (const auto name :
           zigzag::rankAfter(from_, profile.cell, fvd_.vars)) {
        charge();
        const auto copy = copyCell(name);
        appendToRank(into_, fresh, ivd_.vars, copy);
        if (const auto value = from_.linked(name, fvd_.values))
          zigzag::expectWritten(
              into_.link(copy, ivd_.values, DimVector::POS, copyGraph(*value)));
      }
      appendToRank(into_, intoAgent(), to_.trust, fresh);
    }
    // Pass 1b: policy views in exact `master + d.clone` order, then
    // `CalibrationRecord`s on `profile + d.epistemic`.
    std::unordered_map<std::string, CellRef> newMasterByPred;
    std::unordered_map<CellRef, CellRef> masterCloneTail;
    for (const auto pred : ranked(into_, intoAgent(), to_.belief)) {
      if (const auto m = into_.linked(pred, to_.epistemic)) {
        newMasterByPred.emplace(into_.textOf(pred), *m);
        CellRef tail = *m;
        while (const auto next = into_.linked(tail, to_.clone)) tail = *next;
        masterCloneTail.emplace(*m, tail);
      }
    }
    std::vector<const TranslationPlan::Calibration *> orderedViews;
    orderedViews.reserve(plan.calibrations.size());
    for (const auto &calib : plan.calibrations) orderedViews.push_back(&calib);
    std::ranges::sort(orderedViews, [](const auto *a, const auto *b) {
      return std::tie(a->predicate, a->viewOrder) <
             std::tie(b->predicate, b->viewOrder);
    });
    for (const auto *calib : orderedViews) {
      const auto masterIt = newMasterByPred.find(calib->predicate);
      if (masterIt == newMasterByPred.end()) inconsistent(kCalibPolicyView);
      const auto copy = copyCell(calib->policyView);
      auto &tail      = masterCloneTail.at(masterIt->second);
      zigzag::expectWritten(into_.link(tail, to_.clone, DimVector::POS, copy));
      tail = copy;
    }
    for (const auto &calib : plan.calibrations) {
      charge();
      const auto profIt = map_.find(calib.profile);
      if (profIt == map_.end()) inconsistent("calibration profile");
      appendToRank(into_, profIt->second, to_.epistemic, copyGraph(calib.cell));
    }
    // Pass 1c: carried `group_epoch` and `DependenceGroup`s on each predicate
    // policy master, rebuilding `members` `+d.step` links between Pass-1
    // mapped `d.clone` member occurrences.
    for (const auto &pg : plan.predicateGroups) {
      const auto masterIt = newMasterByPred.find(pg.predicate);
      if (masterIt == newMasterByPred.end()) inconsistent(kPolicyGroups);
      const CellRef newMaster = masterIt->second;
      if (pg.groupEpoch != 0) {
        const auto epCell =
            fieldValue(into_, ivd_, newMaster, kPolicyGroupEpoch);
        if (!epCell) inconsistent(kPolicyGroupEpoch);
        charge();
        zigzag::expectWritten(
            into_.setValueBits(*epCell, xanadu::ValueKind::Int64,
                               static_cast<std::uint64_t>(pg.groupEpoch)));
        auto text = std::to_string(pg.groupEpoch);
        auto span = spans_.find(text);
        if (span == spans_.end()) {
          if (const auto left = into_.remainingScratchBytes();
              left && text.size() > *left)
            throw Refused{TransferRefusal::make(
                TransferCode::PeakCopyBudget, route_, ActorError::ResourceLimit,
                {.subject    = "scratch bytes",
                 .savedCount = text.size(),
                 .limit      = *left})};
          auto interned = into_.intern(text);
          span          = spans_.emplace(std::move(text), interned).first;
        }
        const std::array one{span->second};
        zigzag::expectWritten(into_.setContent(*epCell, one));
      }
      if (!pg.groups.empty()) {
        const auto newGroupsList =
            fieldValue(into_, ivd_, newMaster, kPolicyGroups);
        if (!newGroupsList) inconsistent(kPolicyGroups);
        const auto freshHead = copyGraph(pg.groups.front().cell);
        zigzag::expectWritten(
            into_.link(*newGroupsList, to_.grab, DimVector::POS, freshHead));
        for (const auto &g : pg.groups) {
          (void)copyGraph(g.cell);
          for (std::size_t j = 0; j + 1 < g.members.size(); ++j) {
            charge();
            zigzag::expectWritten(into_.link(map_.at(g.members[j]), to_.step,
                                             DimVector::POS,
                                             map_.at(g.members[j + 1])));
          }
        }
      }
    }
    // Pass 2: each record, re-linked in its old order to the mapped support or
    // calibration record, its `profile` field pointing at the mapped view.
    for (const auto &record : plan.records) {
      charge();
      const auto anchor = map_.find(record.anchor);
      if (anchor == map_.end()) inconsistent("record anchor");
      appendToRank(into_, anchor->second,
                   record.underCalib ? to_.trust : to_.epistemic,
                   copyGraph(record.cell));
    }
    // Pass 3: every edge of every cell this routine made has both ends mapped
    // and the new cell holds the same edge.
    const std::array<std::pair<std::optional<DimRef>, DimRef>, 7> edges{
        {{dims_.vars, to_.vars},
         {dims_.values, to_.values},
         {dims_.grab, to_.grab},
         {dims_.step, to_.step},
         {dims_.clone, to_.clone},
         {dims_.trust, to_.trust},
         {dims_.epistemic, to_.epistemic}}};
    for (std::size_t i = start; i < made_.size(); ++i) {
      const auto [old, fresh] = made_[i];
      for (const auto &[was, now] : edges) {
        charge();
        if (!was) continue;
        const auto next = from_.linked(old, *was);
        if (!next) continue;
        const auto found = map_.find(*next);
        if (found == map_.end() || into_.linked(fresh, now) != found->second)
          inconsistent(from_.textOf(*was));
      }
    }
    if (made_.size() - start != plan.copiedCells)
      inconsistent("copied", made_.size() - start, plan.copiedCells);
    // Pass 4 (`ML-7`): when `health_fraction` is in `policy.features` and a
    // carried calibration record has a stale `counted_codes_version`, open a
    // fresh `CalibrationRecord` at `model_epoch + 1` stamped with
    // `kHealthRefusalCodesVersion`.
    const auto mintCell = [&](std::string_view text) -> CellRef {
      charge();
      if (into_.remainingCellAllowance() == 0)
        throw Refused{TransferRefusal::make(TransferCode::PeakCopyBudget,
                                            route_, ActorError::ResourceLimit,
                                            {.subject = "cells"})};
      const auto cell = into_.makeCell();
      std::string key(text);
      auto span = spans_.find(key);
      if (span == spans_.end()) {
        if (const auto left = into_.remainingScratchBytes();
            left && key.size() > *left)
          throw Refused{TransferRefusal::make(TransferCode::PeakCopyBudget,
                                              route_, ActorError::ResourceLimit,
                                              {.subject    = "scratch bytes",
                                               .savedCount = key.size(),
                                               .limit      = *left})};
        auto interned = into_.intern(key);
        span          = spans_.emplace(std::move(key), interned).first;
      }
      const std::array one{span->second};
      zigzag::expectWritten(into_.setContent(cell, one));
      ++minted_;
      return cell;
    };
    const auto mintScalar = [&](auto v) -> CellRef {
      const auto cell = mintCell("");
      if constexpr (std::is_same_v<decltype(v), double>) {
        zigzag::expectWritten(into_.setValueBits(
            cell, xanadu::ValueKind::Double, std::bit_cast<std::uint64_t>(v)));
      } else {
        zigzag::expectWritten(into_.setValueBits(
            cell, xanadu::ValueKind::Int64, static_cast<std::uint64_t>(v)));
      }
      return cell;
    };
    for (const auto &ml7 : plan.ml7Epochs) {
      const auto profIt   = map_.find(ml7.profile);
      const auto masterIt = newMasterByPred.find(ml7.predicate);
      if (profIt == map_.end() || masterIt == newMasterByPred.end())
        inconsistent("ml7");
      const auto rec = mintCell(kCalibRecordName);
      std::optional<CellRef> tail;
      const auto addField = [&](std::string_view fname, CellRef valCell) {
        const auto nameCell = mintCell(fname);
        if (!tail) {
          zigzag::expectWritten(
              into_.link(rec, ivd_.vars, DimVector::POS, nameCell));
        } else {
          zigzag::expectWritten(
              into_.link(*tail, ivd_.vars, DimVector::POS, nameCell));
        }
        zigzag::expectWritten(
            into_.link(nameCell, ivd_.values, DimVector::POS, valCell));
        tail = nameCell;
      };
      const auto pv = mintCell(kEpistemicPolicyRecordName);
      auto &mTail   = masterCloneTail.at(masterIt->second);
      zigzag::expectWritten(into_.link(mTail, to_.clone, DimVector::POS, pv));
      mTail = pv;
      addField(kCalibPrincipal, mintCell(ml7.principal));
      addField(kCalibPredicate, mintCell(ml7.predicate));
      addField(kCalibDomain, mintCell(ml7.domain));
      addField(kCalibCalibrationEpoch, mintScalar(ml7.calibrationEpoch));
      addField(kCalibModelEpoch, mintScalar(ml7.modelEpoch));
      addField(kCalibFeatureSchema, mintScalar(ml7.featureSchema));
      addField(kCalibKeyHash, mintCell(ml7.keyHash));
      addField(kCalibPolicyView, pv);
      addField(kCalibAlpha, mintScalar(ml7.priorAlpha));
      addField(kCalibBeta, mintScalar(ml7.priorBeta));
      addField(kCalibLabelCount, mintScalar(std::int64_t{0}));
      addField(kCalibNextOrdinal, mintScalar(std::int64_t{0}));
      addField(kCalibLedgerCells, mintScalar(std::int64_t{0}));
      addField(kCalibCountedCodesVersion, mintScalar(static_cast<std::int64_t>(
                                              kHealthRefusalCodesVersion)));
      addField(kCalibLedger, mintCell(kListContent));
      appendToRank(into_, profIt->second, to_.epistemic, rec);
    }
  }

  [[nodiscard]] std::uint64_t charges() const noexcept { return charges_; }
  [[nodiscard]] std::uint64_t cells() const noexcept {
    return made_.size() + minted_;
  }
  void bindAgent(CellRef agent) { agent_ = agent; }

private:
  [[nodiscard]] CellRef intoAgent() const { return agent_; }

  const zigzag::ArenaManifold &from_;
  zigzag::ArenaManifold &into_;
  std::unordered_map<CellRef, CellRef> &map_;
  std::uint64_t &work_;
  TransferRoute route_;
  OwnedGraphDims dims_;
  DimBinding to_;
  ValueDims fvd_{}, ivd_{};
  std::vector<std::pair<DimRef, DimRef>> pairs_;
  std::unordered_map<std::string, xanadu::PrimediaSpan> spans_;
  CellRef agent_{};
  std::uint64_t charges_{0};
  std::uint64_t minted_{0};
  std::vector<std::pair<CellRef, CellRef>> made_;
};

} // namespace

std::expected<TranslationReport, TransferRefusal>
applyTranslation(const TranslationPlan &plan, const ApplyRequest &request) {
  if (!valueDimsOf(request.plan.fromDims)) return TranslationReport{};
  try {
    Copier copier(request.plan, request);
    copier.bindAgent(request.intoAgent);
    copier.run(plan);
    return TranslationReport{.cells   = copier.cells(),
                             .charges = copier.charges()};
  } catch (Refused &refused) {
    return std::unexpected(std::move(refused.refusal));
  } catch (const std::exception &e) {
    // Every arena refusal is a typed refusal the host can read; the message
    // names an arena limit, never a cell's text.
    GLEDITOR_LOG_DEBUG(kLog, "translation stopped by the arena: {}", e.what());
    return std::unexpected(TransferRefusal::make(
        TransferCode::StateInconsistent, request.plan.route, kFailed,
        {.subject = "arena"}));
  }
}

EpistemicTranslator defaultEpistemicTranslator() {
  return [](const TranslationPlan &plan, const ApplyRequest &request) {
    return applyTranslation(plan, request);
  };
}

// -- Digest
// --------------------------------------------------------------------

namespace {

class Stream {
public:
  void tag(char c) { out_.push_back(c); }
  void number(std::uint64_t v) {
    for (int i = 0; i < 8; ++i)
      out_.push_back(static_cast<char>((v >> (8 * i)) & 0xFFU));
  }
  void bytes(std::string_view text) {
    number(text.size());
    out_.append(text);
  }
  [[nodiscard]] const std::string &str() const { return out_; }

private:
  std::string out_;
};

class Hasher {
public:
  Hasher(const zigzag::ArenaManifold &arena, const OwnedGraphDims &dims,
         const std::unordered_map<CellRef, std::size_t> &views)
      : a_(arena), vars_(*dims.vars), values_(*dims.values), grab_(dims.grab),
        step_(dims.step), views_(views) {}

  /// The cell's data, then, when @p fields, its field names with their
  /// values, then its value and its list elements. A name cell is entered
  /// without its own `vars` link, which is its next sibling.
  void cell(CellRef c, bool fields,
            std::span<const std::string_view> skip = {}) {
    if (!seen_.insert(c).second) {
      s_.tag('R');
      return;
    }
    s_.tag('C');
    s_.bytes(rendered(c));
    if (fields)
      for (const auto name : zigzag::rankAfter(a_, c, vars_)) {
        if (std::ranges::contains(skip, a_.textOf(name))) continue;
        s_.tag('N');
        cell(name, false);
      }
    if (const auto v = a_.linked(c, values_)) {
      s_.tag('V');
      if (const auto view = views_.find(*v); view != views_.end()) {
        s_.tag('W');
        s_.number(view->second);
      } else {
        cell(*v, true);
      }
    }
    if (const auto first = grab_ ? a_.linked(c, *grab_) : std::nullopt) {
      s_.tag('L');
      cell(*first, true);
      if (step_)
        for (const auto e : zigzag::rankAfter(a_, *first, *step_))
          cell(e, true);
    }
  }
  Stream &out() { return s_; }

private:
  /// What both roads keep of a cell: its text, or for a computed scalar,
  /// which has none, the rendering a checkpoint gives it. A checkpoint types
  /// text that reads as a number or a truth word ("42", "1e3", "on") and
  /// renders a computed scalar canonically, so the kind and the bits differ
  /// between a resume and the live arena an upgrade reads while the text
  /// agrees. That kind change is why this reads text rather than the value:
  /// the typed cell keeps the user's spelling through any number of
  /// checkpoints and resumes, so the text is the one half every road shares.
  /// The price is that a string and a scalar spelled alike digest alike,
  /// which a checkpoint already makes them.
  [[nodiscard]] std::string rendered(CellRef c) const {
    auto text = a_.textOf(c);
    if (!text.empty()) return text;
    switch (a_.valueKindOf(c)) {
    case xanadu::ValueKind::Int64:
      return xanadu::scalarValue(a_.asInt64(c).value_or(0)).text;
    case xanadu::ValueKind::Bool:
      return xanadu::scalarValue(a_.asBool(c).value_or(false)).text;
    case xanadu::ValueKind::Double: {
      const auto bits = a_.slot(c)->valueBits;
      const auto d    = std::bit_cast<double>(bits);
      // A checkpoint refuses a signalling NaN, so no road renders one.
      if (xanadu::isSignallingNaN(d)) return "snan:" + std::to_string(bits);
      return xanadu::scalarValue(d).text;
    }
    default:
      return text;
    }
  }

  const zigzag::ArenaManifold &a_;
  DimRef vars_, values_;
  std::optional<DimRef> grab_, step_;
  const std::unordered_map<CellRef, std::size_t> &views_;
  Stream s_;
  std::unordered_set<CellRef> seen_;
};

} // namespace

std::string epistemicStateDigest(const zigzag::ArenaManifold &arena,
                                 const CellRef agent,
                                 const OwnedGraphDims &dims,
                                 const DigestMode mode) {
  const auto vd = valueDimsOf(dims);
  if (!vd) return xanadu::sha256Hex("");
  std::unordered_map<CellRef, std::size_t> views;
  const auto profiles = ranked(arena, agent, dims.trust);
  for (const auto profile : profiles) {
    std::size_t position = 0;
    // A clone ring would never end; the plan refuses one, and the digest
    // stops at the first repeat (S-8).
    for (auto v               = dims.clone ? arena.linked(profile, *dims.clone)
                                           : std::nullopt;
         v && v != profile; v = arena.linked(*v, *dims.clone))
      if (!views.emplace(*v, position++).second) break;
  }
  Hasher h(arena, dims, views);
  constexpr std::array<std::string_view, 2> clock{kProfileLastReceive,
                                                  kProfileLastContact};
  const auto records = [&](CellRef anchor, std::optional<DimRef> dim) {
    for (const auto record : ranked(arena, anchor, dim)) {
      h.out().tag('R');
      h.cell(record, true);
    }
  };
  if (dims.epistemic)
    for (const auto cell : ranked(arena, agent, dims.epistemic)) {
      const auto name = arena.textOf(cell);
      if (name != kShapeHeaderName && name != kStateVersionHeaderName) {
        h.out().tag('A');
        h.cell(cell, true);
      }
    }
  for (const auto profile : profiles) {
    h.out().tag('P');
    h.cell(profile, true,
           mode == DigestMode::ModuloClock
               ? std::span{clock}
               : std::span<const std::string_view>{});
    std::unordered_set<CellRef> chain;
    for (auto v = dims.clone ? arena.linked(profile, *dims.clone)
                             : std::nullopt;
         v && chain.insert(*v).second; v = arena.linked(*v, *dims.clone)) {
      h.out().tag('Z');
      h.out().bytes(arena.textOf(*v));
    }
    for (const auto calib : ranked(arena, profile, dims.epistemic)) {
      h.out().tag('K');
      h.cell(calib, true);
      records(calib, dims.trust);
    }
  }
  for (const auto predicate : ranked(arena, agent, dims.belief)) {
    if (!dims.epistemic || !arena.linked(predicate, *dims.epistemic)) continue;
    h.out().tag('B');
    h.out().bytes(arena.textOf(predicate));
    if (const auto master = arena.linked(predicate, *dims.epistemic)) {
      if (const auto ep = fieldValue(arena, *vd, *master, kPolicyGroupEpoch)) {
        h.out().tag('E');
        h.cell(*ep, false);
      }
      if (const auto groups = fieldValue(arena, *vd, *master, kPolicyGroups)) {
        h.out().tag('G');
        h.cell(*groups, true);
      }
    }
    for (const auto clause : ranked(arena, predicate, dims.clause))
      for (const auto support : ranked(arena, clause, dims.source)) {
        h.out().tag('S');
        h.out().bytes(arena.textOf(support));
        records(support, dims.epistemic);
      }
  }
  if (mode == DigestMode::Full) {
    const auto probe = probeEpistemicState(arena, agent, dims);
    h.out().tag('H');
    h.out().number(static_cast<std::uint64_t>(probe.shape.value_or(-1)));
  }
  return xanadu::sha256Hex(h.out().str());
}

} // namespace xanadu::vagent::runtime
