/**
 * @file vagent_epistemic_policy_test.cpp
 * @brief P19 I3-1a: the `arbitrated by` policy, its checker and lowering.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/runtime/checker.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"
#include "common/xanadu/vagent/runtime/epistemic_policy.hpp"
#include "common/xanadu/vagent/runtime/parser.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/vagent/runtime/upgrade_schema.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vagent::runtime;

constexpr std::string_view kContinuous =
    R"(predicate at(key who: Str, x: Float, y: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.7,
    prior_alpha: 1, prior_beta: 1.5, clock: "actor_mapped", max_age: 3s,
    decay: 1500ms, cluster_tolerance: 0.25, frame: "map_enu",
    units: "metres", min_variance: 0.0001, max_variance: 100.0,
    max_slew: 15))";

constexpr std::string_view kDiscrete =
    R"(predicate door(key id: Str, state: Str)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 2, prior_beta: 2, clock: "wall", max_age: 10s))";

std::expected<CheckedUnit, std::vector<CheckError>>
checkSource(std::string_view source) {
  auto unit = parseUnit(source);
  EXPECT_TRUE(unit) << (unit ? "" : formatParseError(unit.error()));
  if (!unit) return std::unexpected(std::vector<CheckError>{});
  return check(*unit);
}

std::vector<CheckErrorCode> codes(std::string_view source) {
  std::vector<CheckErrorCode> out;
  auto checked = checkSource(source);
  if (checked) return out;
  for (const auto &e : checked.error()) out.push_back(e.code);
  return out;
}

bool refuses(std::string_view source, CheckErrorCode code) {
  return std::ranges::contains(codes(source), code);
}

std::string withAgent(std::string_view decls, std::string_view body = "") {
  return std::string(decls) + "\nagent A {\n" + std::string(body) + "\n}\n";
}

const ArbitrationPolicy &policyOf(const CheckedUnit &unit,
                                  const std::string &predicate) {
  return *unit.predicates.at(predicate).policy;
}

TEST(VagentEpistemicPolicy, ContinuousPolicyIsTypedAcrossLines) {
  auto checked = checkSource(withAgent(kContinuous));
  ASSERT_TRUE(checked);
  const ArbitrationPolicy p = policyOf(*checked, "at");
  EXPECT_EQ(p.strategy, ArbitrationStrategy::Truest);
  EXPECT_TRUE(p.continuous);
  EXPECT_EQ(p.model, "beta_reputation");
  EXPECT_DOUBLE_EQ(p.minConfidence, 0.7);
  // An integer literal widens to the Float constant it denotes.
  EXPECT_DOUBLE_EQ(p.priorAlpha, 1.0);
  EXPECT_EQ(p.clock, ObservationClock::ActorMapped);
  EXPECT_EQ(p.maxAgeMs, 3000);
  EXPECT_EQ(p.decayMs, 1500);
  EXPECT_EQ(p.clockSkewMs, 0);
  EXPECT_EQ(p.frame, "map_enu");
  EXPECT_EQ(p.maxSlew, 15.0);
  EXPECT_FALSE(p.innovation);
}

TEST(VagentEpistemicPolicy, DiscretePolicyAndPlainPredicatesAreUnchanged) {
  auto checked = checkSource(
      withAgent(std::string(kDiscrete) + "\npredicate plain(x: Int)"));
  ASSERT_TRUE(checked);
  EXPECT_FALSE(policyOf(*checked, "door").continuous);
  EXPECT_EQ(policyOf(*checked, "door").clock, ObservationClock::Wall);
  EXPECT_FALSE(checked->predicates.at("plain").policy);
}

TEST(VagentEpistemicPolicy, ContextualWordsStayUsableAsNames) {
  // `arbitrated` and the strategy words mean something only after a
  // predicate's parameter list.
  EXPECT_TRUE(checkSource(withAgent("predicate arbitrated(x: Int)\n"
                                    "predicate truest(x: Int)\n"
                                    "predicate consensus(x: Int)")));
}

TEST(VagentEpistemicPolicy, HashIgnoresKeyOrderAndTracksEveryValue) {
  auto a = checkSource(withAgent(kDiscrete));
  auto b = checkSource(withAgent(
      R"(predicate door(key id: Str, state: Str)
  arbitrated by ranked(max_age: 10s, clock: "wall", prior_beta: 2,
    prior_alpha: 2.0, min_confidence: 0.5, model: "beta_reputation"))"));
  auto c = checkSource(withAgent(
      R"(predicate door(key id: Str, state: Str)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 2, prior_beta: 2, clock: "wall", max_age: 11s))"));
  ASSERT_TRUE(a && b && c);
  EXPECT_EQ(policyOf(*a, "door"), policyOf(*b, "door"));
  EXPECT_EQ(policyHash(policyOf(*a, "door")), policyHash(policyOf(*b, "door")));
  EXPECT_NE(policyHash(policyOf(*a, "door")), policyHash(policyOf(*c, "door")));
  EXPECT_EQ(policyHash(policyOf(*a, "door")).size(), 64U);
}

TEST(VagentEpistemicPolicy, EveryKeyRuleRefusesWithItsCode) {
  const std::string base = R"(predicate door(key id: Str, state: Str)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 2, prior_beta: 2, clock: "wall", max_age: 10s)";
  const auto bad         = [&](std::string_view extra) {
    return withAgent(base + std::string(extra) + ")");
  };
  constexpr auto invalid = CheckErrorCode::InvalidEpistemicPolicy;
  EXPECT_TRUE(refuses(bad(", colour: \"red\""), invalid));        // unknown
  EXPECT_TRUE(refuses(bad(", max_age: 5s"), invalid));            // duplicate
  EXPECT_TRUE(refuses(bad(", clock_skew: 3"), invalid));          // type
  EXPECT_TRUE(refuses(bad(", score_tolerance: \"x\""), invalid)); // type
  EXPECT_TRUE(refuses(bad(", frame: \"map\""), invalid)); // continuous-only
  EXPECT_TRUE(refuses(bad(", max_slew: 1.0"), invalid));  // continuous-only
  const auto replaced = [&](std::string_view from, std::string_view to) {
    auto text = base;
    text.replace(text.find(from), from.size(), to);
    return withAgent(text + ")");
  };
  EXPECT_TRUE(refuses(replaced("0.5", "1.5"), invalid));
  EXPECT_TRUE(refuses(replaced("prior_alpha: 2", "prior_alpha: 0"), invalid));
  EXPECT_TRUE(refuses(replaced("\"wall\"", "\"gps\""), invalid));
  EXPECT_TRUE(refuses(replaced("\"beta_reputation\"", "\"sgd\""), invalid));
  EXPECT_TRUE(refuses(replaced("ranked", "loudest"), invalid));
  EXPECT_TRUE(refuses(replaced("ranked", "consensus"), invalid)); // discrete
  EXPECT_TRUE(refuses(replaced(", max_age: 10s", ""), invalid));  // missing
  EXPECT_TRUE(refuses(replaced(", clock: \"wall\"", ""), invalid));
  EXPECT_TRUE(refuses(replaced("prior_beta: 2, ", ""), invalid));
}

TEST(VagentEpistemicPolicy, ContinuousRequirementsAndVarianceDomain) {
  const std::string head = "predicate at(key who: Str, x: Float)\n"
                           "  arbitrated by consensus(model: "
                           "\"beta_reputation\", min_confidence: 0.5, "
                           "prior_alpha: 1, prior_beta: 1, clock: \"wall\", "
                           "max_age: 1s";
  const auto with        = [&](std::string_view keys) {
    return withAgent(head + std::string(keys) + ")");
  };
  const std::string full = ", cluster_tolerance: 0.5, frame: \"enu\", "
                           "units: \"m\", min_variance: 0.01, "
                           "max_variance: 10.0";
  EXPECT_TRUE(checkSource(with(full)));
  EXPECT_TRUE(refuses(with(", frame: \"enu\", units: \"m\", "
                           "min_variance: 0.01, max_variance: 10.0"),
                      CheckErrorCode::MissingClusterTolerance));
  EXPECT_TRUE(refuses(with(", cluster_tolerance: 0.5, units: \"m\", "
                           "min_variance: 0.01, max_variance: 10.0"),
                      CheckErrorCode::InvalidEpistemicPolicy));
  constexpr auto invalid = CheckErrorCode::InvalidEpistemicPolicy;
  const auto variance    = [&](std::string_view lo, std::string_view hi) {
    return with(", cluster_tolerance: 0.5, frame: \"enu\", units: \"m\", "
                      "min_variance: " +
                   std::string(lo) + ", max_variance: " + std::string(hi));
  };
  EXPECT_TRUE(refuses(variance("1e-200", "1.0"), invalid));
  EXPECT_TRUE(refuses(variance("1.0", "1e200"), invalid));
  EXPECT_TRUE(refuses(variance("2.0", "1.0"), invalid));
  EXPECT_TRUE(checkSource(variance("1e-150", "1e150")));
  EXPECT_TRUE(refuses(with(full + ", max_cluster_diameter: 0.1"), invalid));
}

TEST(VagentEpistemicPolicy, ProgramWritesAndAliasFiltersAreIngressOnly) {
  constexpr auto ingress = CheckErrorCode::EpistemicIngressOnly;
  const std::string decls =
      std::string(kDiscrete) + "\npredicate plain(id: Str)\nevent Go { }";
  const auto on = [&](std::string_view body) {
    return withAgent(decls, "on Go { " + std::string(body) + " }");
  };
  EXPECT_TRUE(refuses(on("believe door(\"a\", \"open\")"), ingress));
  EXPECT_TRUE(refuses(on("forget door(\"a\", \"open\")"), ingress));
  EXPECT_TRUE(refuses(on("revise door(\"a\", \"closed\")"), ingress));
  EXPECT_TRUE(refuses(
      withAgent(decls, "on Initialize { believe door(\"a\", \"open\") }"),
      ingress));
  EXPECT_TRUE(
      refuses(on("let xs := findall(?o, door(\"a\", ?o) from self)"), ingress));
  EXPECT_TRUE(checkSource(on("if believes door(\"a\", ?o) from self then ()")));
  // Reading and plain predicates are untouched.
  EXPECT_TRUE(checkSource(on("if believes door(\"a\", ?o) then ()")));
  EXPECT_TRUE(checkSource(on("believe plain(\"a\")")));
  EXPECT_TRUE(checkSource(on("if believes plain(?p) from self then ()")));
  EXPECT_TRUE(checkSource(withAgent(decls, "on +door(?i, ?o) { () }")));
}

TEST(VagentEpistemicPolicy, CompiledPredicateHeadsItsPolicyMaster) {
  auto program = CompiledProgram::fromSource(withAgent(kContinuous));
  ASSERT_TRUE(program) << program.error();
  LocalHost host(std::move(*program));
  const auto pid = host.launch("A", "a");
  ASSERT_TRUE(pid);
  host.pump();
  const auto *context = host.executor().context(*pid);
  const auto agent    = host.executor().agentCell(*pid);
  ASSERT_TRUE(context && agent);
  auto &arena     = const_cast<zigzag::ArenaManifold &>(context->arena);
  const auto dims = registerDimensions(arena);
  std::optional<zigzag::CellRef> predicate;
  for (const auto cell : zigzag::rankAfter(arena, *agent, dims.belief))
    if (arena.textOf(cell) == "at") predicate = cell;
  ASSERT_TRUE(predicate);
  const auto master = arena.linked(*predicate, dims.epistemic);
  ASSERT_TRUE(master);
  EXPECT_EQ(arena.textOf(*master), "EpistemicPolicy");
  std::map<std::string, zigzag::CellRef> fields;
  auto name = arena.linked(*master, context->core.dims().vars);
  while (name) {
    if (const auto value = arena.linked(*name, context->core.dims().values))
      fields.emplace(arena.textOf(*name), *value);
    name = arena.linked(*name, context->core.dims().vars);
  }
  EXPECT_EQ(arena.textOf(fields.at("strategy")), "truest");
  EXPECT_EQ(arena.asDouble(fields.at("min_confidence")), 0.7);
  EXPECT_EQ(arena.asInt64(fields.at("max_age")), 3000);
  EXPECT_EQ(arena.asBool(fields.at("continuous")), true);
  EXPECT_FALSE(fields.contains("innovation")); // absent, not a sentinel
  auto checked = checkSource(withAgent(kContinuous));
  ASSERT_TRUE(checked);
  EXPECT_EQ(arena.textOf(fields.at("hash")),
            policyHash(policyOf(*checked, "at")));
}

TEST(VagentEpistemicPolicy, PeerTellCannotWriteAnArbitratedPredicate) {
  constexpr auto source = R"vagent(
predicate ready(key who: Str, task: Str)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 5s)
agent Worker {
  on Initialize { tell parent ready("x", "build") }
}
agent Hub {
  var plus: Int := 0
  on Initialize { spawn Worker() in inner }
  on +ready(?w, ?o) { plus := plus + 1 }
}
)vagent";
  auto program          = CompiledProgram::fromSource(source);
  ASSERT_TRUE(program) << program.error();
  LocalHost host(std::move(*program));
  const auto hub = host.launch("Hub", "hub");
  ASSERT_TRUE(hub);
  host.pump();
  const auto *context = host.executor().context(*hub);
  const auto agent    = host.executor().agentCell(*hub);
  ASSERT_TRUE(context && agent);
  const auto dims = valueDims(context->core);
  const auto plus = fieldValue(context->arena, dims, *agent, "plus");
  ASSERT_TRUE(plus);
  EXPECT_EQ(context->arena.asInt64(*plus), 0);
}

// Every key of a continuous policy, so each one can be varied or dropped.
std::map<std::string, std::string> fullPolicy() {
  return {{"model", "\"beta_reputation\""},
          {"min_confidence", "0.7"},
          {"prior_alpha", "1"},
          {"prior_beta", "2"},
          {"clock", "\"wall\""},
          {"max_age", "3s"},
          {"clock_skew", "10ms"},
          {"decay", "1s"},
          {"alignment", "50ms"},
          {"score_tolerance", "0.001"},
          {"allow_untested", ""},
          {"cluster_tolerance", "0.25"},
          {"frame", "\"enu\""},
          {"units", "\"m\""},
          {"min_variance", "0.01"},
          {"max_variance", "10.0"},
          {"max_cluster_diameter", "1.0"},
          {"max_slew", "15"},
          {"innovation", "5.99"}};
}

std::string render(const std::map<std::string, std::string> &keys,
                   std::string_view strategy = "truest") {
  std::string args;
  for (const auto &[key, value] : keys)
    // An empty value writes the key alone, which switches the option on.
    args += (args.empty() ? "" : ", ") + key +
            (value.empty() ? std::string() : ": " + value);
  return withAgent("predicate at(key who: Str, x: Float)\n  arbitrated by " +
                   std::string(strategy) + "(" + args + ")");
}

std::optional<std::string> hashOf(const std::string &source) {
  auto checked = checkSource(source);
  if (!checked) return std::nullopt;
  return policyHash(policyOf(*checked, "at"));
}

TEST(VagentEpistemicPolicy, HashChangesWithEveryFieldAndOptionalPresence) {
  const auto base = hashOf(render(fullPolicy()));
  ASSERT_TRUE(base);
  const std::map<std::string, std::string> changed{
      {"min_confidence", "0.71"},
      {"prior_alpha", "1.5"},
      {"prior_beta", "3"},
      {"clock", "\"actor_mapped\""},
      {"max_age", "4s"},
      {"clock_skew", "11ms"},
      // Absent from the base, so this also tests its presence.
      {"max_uncertainty", "2s"},
      {"decay", "2s"},
      {"alignment", "60ms"},
      {"score_tolerance", "0.002"},
      {"cluster_tolerance", "0.3"},
      {"frame", "\"ned\""},
      {"units", "\"km\""},
      {"min_variance", "0.02"},
      {"max_variance", "11.0"},
      {"max_cluster_diameter", "1.5"},
      {"max_slew", "16"},
      {"innovation", "7.81"}};
  for (const auto &[key, value] : changed) {
    auto keys    = fullPolicy();
    keys[key]    = value;
    const auto h = hashOf(render(keys));
    ASSERT_TRUE(h) << key;
    EXPECT_NE(*h, *base) << key;
  }
  auto ranked = hashOf(render(fullPolicy(), "ranked"));
  ASSERT_TRUE(ranked);
  EXPECT_NE(*ranked, *base);
  // Dropping an optional key changes the hash unless its resolved default
  // equals the value dropped.
  for (const auto *key :
       {"clock_skew", "decay", "alignment", "score_tolerance", "allow_untested",
        "max_cluster_diameter", "max_slew", "innovation"}) {
    auto keys = fullPolicy();
    keys.erase(key);
    const auto h = hashOf(render(keys));
    ASSERT_TRUE(h) << key;
    EXPECT_NE(*h, *base) << key;
  }
  auto explicitDefaults               = fullPolicy();
  explicitDefaults["score_tolerance"] = "1e-9";
  explicitDefaults["clock_skew"]      = "0s";
  explicitDefaults["max_uncertainty"] = "3s"; // max_age
  explicitDefaults.erase("allow_untested");
  auto omitted = fullPolicy();
  for (const auto *key : {"score_tolerance", "clock_skew", "allow_untested"})
    omitted.erase(key);
  EXPECT_EQ(hashOf(render(explicitDefaults)), hashOf(render(omitted)));
  // An Int literal and the Float it denotes are one constant.
  auto asFloat           = fullPolicy();
  asFloat["prior_alpha"] = "1.0";
  EXPECT_EQ(hashOf(render(asFloat)), base);
  // +0.0 and -0.0 are one constant too.
  auto zero = fullPolicy(), negativeZero = fullPolicy();
  zero["score_tolerance"]         = "0.0";
  negativeZero["score_tolerance"] = "-0.0";
  EXPECT_EQ(hashOf(render(zero)), hashOf(render(negativeZero)));
}

TEST(VagentEpistemicPolicy, EveryDomainBoundaryAcceptsOrRefuses) {
  struct Case {
    const char *key;
    const char *value;
    bool accepted;
  };
  const Case cases[] = {
      {"min_confidence", "0", true},
      {"min_confidence", "1", true},
      {"min_confidence", "-0.1", false},
      {"min_confidence", "1.000001", false},
      {"prior_alpha", "1e12", true},
      {"prior_alpha", "0", false},
      {"prior_alpha", "-1", false},
      {"prior_alpha", "1.1e12", false},
      {"prior_beta", "0.5", true},
      {"prior_beta", "0", false},
      {"max_age", "1ms", true},
      {"max_age", "0s", false},
      {"max_age", "-1s", false},
      {"max_age", "1000000000001ms", false},
      {"clock_skew", "0s", true},
      {"clock_skew", "-1ms", false},
      {"max_uncertainty", "3s", true}, // max_age
      {"max_uncertainty", "1ms", true},
      {"max_uncertainty", "3001ms", false},
      {"max_uncertainty", "0s", false},
      {"decay", "0s", false},
      {"alignment", "0s", true},
      {"alignment", "-1ms", false},
      {"score_tolerance", "0", true},
      {"score_tolerance", "-1e-9", false},
      {"cluster_tolerance", "0", false},
      {"cluster_tolerance", "-1", false},
      {"max_cluster_diameter", "0.25", true},
      {"max_cluster_diameter", "0.2", false},
      {"max_slew", "0", false},
      {"max_slew", "-1", false},
      {"innovation", "0", false},
      {"frame", "\"\"", false},
      {"units", "\"\"", false},
      {"allow_untested", "1", false},
      {"clock", "\"gps\"", false},
      // Integers widen only while the double is exact (2^53 + 1 is not).
      {"max_slew", "9007199254740993", false},
      {"max_slew", "9007199254740992", true},
  };
  for (const auto &c : cases) {
    auto keys         = fullPolicy();
    keys[c.key]       = c.value;
    const auto source = render(keys);
    if (c.accepted) {
      EXPECT_TRUE(checkSource(source)) << c.key << " " << c.value;
    } else {
      EXPECT_TRUE(refuses(source, CheckErrorCode::InvalidEpistemicPolicy))
          << c.key << " " << c.value;
    }
  }
  // Consensus can never expose untested hypotheses.
  EXPECT_TRUE(refuses(render(fullPolicy(), "consensus"),
                      CheckErrorCode::InvalidEpistemicPolicy));
  auto tested = fullPolicy();
  tested.erase("allow_untested");
  EXPECT_TRUE(checkSource(render(tested, "consensus")));
  // A non-numeric value cannot be negated.
  auto negatedText     = fullPolicy();
  negatedText["frame"] = "-\"enu\"";
  EXPECT_FALSE(parseUnit(render(negatedText)));
}

TEST(VagentEpistemicPolicy, PolicyMasterSurvivesResumeAndSamePolicyUpgrade) {
  const std::string source =
      withAgent(kDiscrete, "var n: Int := 1\n  on Ping { n := n + 1 }") +
      "event Ping { }\n";
  auto program = CompiledProgram::fromSource(source);
  ASSERT_TRUE(program) << program.error();
  LocalHost host(std::move(*program));
  const auto pid = host.launch("A", "a");
  ASSERT_TRUE(pid);
  host.pump();
  const auto masterOf =
      [](LocalHost &h,
         const xanadu::identity::ActorPid &p) -> std::optional<std::string> {
    const auto *context = h.executor().context(p);
    const auto agent    = h.executor().agentCell(p);
    if (!context || !agent) return std::nullopt;
    auto &arena     = const_cast<zigzag::ArenaManifold &>(context->arena);
    const auto dims = registerDimensions(arena);
    for (const auto cell : zigzag::rankAfter(arena, *agent, dims.belief))
      if (arena.textOf(cell) == "door")
        if (const auto master = arena.linked(cell, dims.epistemic))
          return arena.textOf(*master);
    return std::nullopt;
  };
  EXPECT_EQ(masterOf(host, *pid), "EpistemicPolicy");
  // The same program as a new version keeps its policy, so it upgrades.
  auto same = CompiledProgram::fromSource(source + "\n");
  ASSERT_TRUE(same) << same.error();
  auto held = host.retainProgram(std::move(*same));
  ASSERT_TRUE(host.upgrade(*pid, held));
  EXPECT_EQ(masterOf(host, *pid), "EpistemicPolicy");
  // A changed policy is a breaking change, refused without mutation.
  std::string changed = source;
  changed.replace(changed.find("10s"), 3, "12s");
  auto next = CompiledProgram::fromSource(changed);
  ASSERT_TRUE(next) << next.error();
  auto heldNext     = host.retainProgram(std::move(*next));
  const auto before = host.executor().context(*pid);
  EXPECT_FALSE(host.upgrade(*pid, heldNext));
  EXPECT_EQ(host.executor().context(*pid), before);
  // Resume on another host recompiles the master beside the predicate.
  const auto checkpoint = host.executor().checkpoint(*pid);
  ASSERT_TRUE(checkpoint);
  auto again = CompiledProgram::fromSource(source + "\n");
  ASSERT_TRUE(again) << again.error();
  LocalHost later(std::move(*again));
  const auto resumed = later.executor().resume(*checkpoint);
  ASSERT_TRUE(resumed);
  later.pump();
  EXPECT_EQ(masterOf(later, *resumed), "EpistemicPolicy");
}
TEST(VagentEpistemicPolicy, UpgradeSchemaCarriesAndComparesThePolicy) {
  // `CheckedUnit` refers to its parsed unit, which must outlive the schema
  // builder that reads it.
  const auto schemaOf = [](std::string_view source) {
    auto unit = parseUnit(source);
    EXPECT_TRUE(unit);
    auto checked = check(*unit);
    EXPECT_TRUE(checked);
    auto schema = makeUpgradeSchema(*checked);
    EXPECT_TRUE(schema);
    return *schema;
  };
  const auto before = schemaOf(withAgent(kDiscrete));
  ASSERT_TRUE(before.predicates.at("door").epistemicPolicy);
  EXPECT_EQ(before.predicates.at("door").epistemicPolicy->hash.size(), 64U);
  const auto policyChanges = [](const auto &changes) {
    return std::ranges::count_if(changes, [](const UpgradeChange &c) {
      return c.kind == UpgradeChangeKind::EpistemicPolicy;
    });
  };
  EXPECT_EQ(policyChanges(compareUpgradeSchemas(before, before)), 0);
  std::string changed(kDiscrete);
  changed.replace(changed.find("10s"), 3, "12s");
  const auto after =
      compareUpgradeSchemas(before, schemaOf(withAgent(changed)));
  ASSERT_EQ(policyChanges(after), 1);
  const auto change = std::ranges::find(
      after, UpgradeChangeKind::EpistemicPolicy, &UpgradeChange::kind);
  EXPECT_TRUE(upgradeChangeRequiresRefusal(*change));
  EXPECT_NE(change->oldHash, change->newHash);
  // Dropping the policy is a change too, never a silent downgrade.
  const auto dropped = compareUpgradeSchemas(
      before, schemaOf(withAgent("predicate door(key id: Str, state: Str)")));
  EXPECT_EQ(policyChanges(dropped), 1);
}

// -- I4-1a: vagent-policy-3, closed 35-key table, SGD static gate, domain
// policy master -------------------------------------------------------------

PolicyArg numArg(std::string key, double value) {
  PolicyArg arg;
  arg.key              = std::move(key);
  arg.value.kind       = ELiteral::Kind::Float;
  arg.value.floatValue = value;
  return arg;
}

PolicyArg intArg(std::string key, std::int64_t value) {
  PolicyArg arg;
  arg.key            = std::move(key);
  arg.value.kind     = ELiteral::Kind::Int;
  arg.value.intValue = value;
  return arg;
}

PolicyArg durArg(std::string key, std::int64_t ms) {
  PolicyArg arg;
  arg.key              = std::move(key);
  arg.value.kind       = ELiteral::Kind::Duration;
  arg.value.durationMs = ms;
  return arg;
}

PolicyArg strArg(std::string key, std::string value) {
  PolicyArg arg;
  arg.key        = std::move(key);
  arg.value.kind = ELiteral::Kind::Str;
  arg.value.text = std::move(value);
  return arg;
}

PolicyArg listArg(std::string key, std::vector<std::string> items) {
  PolicyArg arg;
  arg.key    = std::move(key);
  arg.isList = true;
  for (auto &item : items) {
    ELiteral lit;
    lit.kind = ELiteral::Kind::Str;
    lit.text = std::move(item);
    arg.listValues.push_back(std::move(lit));
  }
  return arg;
}

ArbitrationClause baseClause(std::string model, bool continuous = true) {
  ArbitrationClause clause;
  clause.strategy = "truest";
  clause.args.push_back(strArg("model", std::move(model)));
  clause.args.push_back(numArg("min_confidence", 0.5));
  clause.args.push_back(numArg("prior_alpha", 1.0));
  clause.args.push_back(numArg("prior_beta", 1.0));
  clause.args.push_back(strArg("clock", "wall"));
  clause.args.push_back(durArg("max_age", 3000));
  if (continuous) {
    clause.args.push_back(numArg("cluster_tolerance", 0.5));
    clause.args.push_back(strArg("frame", "enu"));
    clause.args.push_back(strArg("units", "m"));
    clause.args.push_back(numArg("min_variance", 0.01));
    clause.args.push_back(numArg("max_variance", 10.0));
  }
  return clause;
}

void setArg(ArbitrationClause &clause, PolicyArg replacement) {
  for (auto &arg : clause.args) {
    if (arg.key == replacement.key) {
      arg = std::move(replacement);
      return;
    }
  }
  clause.args.push_back(std::move(replacement));
}

bool hasIssueFor(const std::vector<PolicyIssue> &issues,
                 std::string_view substr) {
  return std::ranges::any_of(issues, [&](const PolicyIssue &i) {
    return i.message.find(substr) != std::string::npos;
  });
}

TEST(VagentEpistemicPolicy, V3DefaultsAndCanonicalEncodingAreComplete) {
  EXPECT_EQ(kPolicyEncoding, "vagent-policy-3");
  auto discrete = checkSource(withAgent(kDiscrete));
  ASSERT_TRUE(discrete);
  const auto &d = policyOf(*discrete, "door");
  EXPECT_EQ(d.clockSkewMs, 0);
  EXPECT_EQ(d.maxUncertaintyMs, d.maxAgeMs);
  EXPECT_FALSE(d.decayMs.has_value());
  EXPECT_EQ(d.alignmentMs, 0);
  EXPECT_DOUBLE_EQ(d.scoreTolerance, 1e-9);
  EXPECT_FALSE(d.allowUntested);
  EXPECT_EQ(d.risk, RiskModel::Mean);
  EXPECT_FALSE(d.c.has_value());
  EXPECT_DOUBLE_EQ(d.epsilonW, 1e-6);
  EXPECT_DOUBLE_EQ(d.epsilonFloor, 1e-3);
  EXPECT_EQ(d.feedbackHorizonMs, d.maxAgeMs);
  EXPECT_EQ(d.alternativeSet, AlternativeSet::Open);

  const std::string canonical = canonicalPolicy(d);
  EXPECT_TRUE(canonical.starts_with("vagent-policy-3"));
  ASSERT_GT(canonical.size(), kPolicyEncoding.size());
  EXPECT_EQ(canonical[kPolicyEncoding.size()], '\0');

  // `risk: "lcb"` defaults `c` to 1.0, and omitted defaults match explicit.
  auto lcbDefault  = checkSource(withAgent(
      R"(predicate door(key id: Str, open: Bool)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 2, prior_beta: 2, clock: "wall", max_age: 10s,
    risk: "lcb"))"));
  auto lcbExplicit = checkSource(withAgent(
      R"(predicate door(key id: Str, open: Bool)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 2, prior_beta: 2, clock: "wall", max_age: 10s,
    risk: "lcb", c: 1.0, alignment: 0ms, score_tolerance: 1e-9,
    epsilon_w: 1e-6, epsilon_floor: 1e-3, feedback_horizon: 10s,
    alternative_set: "open"))"));
  ASSERT_TRUE(lcbDefault && lcbExplicit);
  EXPECT_EQ(policyOf(*lcbDefault, "door").risk, RiskModel::Lcb);
  EXPECT_EQ(policyOf(*lcbDefault, "door").c, std::optional{1.0});
  EXPECT_EQ(policyHash(policyOf(*lcbDefault, "door")),
            policyHash(policyOf(*lcbExplicit, "door")));
  EXPECT_NE(policyHash(policyOf(*lcbDefault, "door")), policyHash(d));

  // Every new I4-1a field changes policyHash().
  auto baseKeys       = fullPolicy();
  const auto baseHash = hashOf(render(baseKeys));
  ASSERT_TRUE(baseHash);
  const std::map<std::string, std::string> i4Changes{
      {"risk", "\"lcb\""},
      {"epsilon_w", "1e-5"},
      {"epsilon_floor", "0.01"},
      {"feedback_horizon", "5s"},
      {"alternative_set", "\"functional_exhaustive\""},
  };
  for (const auto &[k, v] : i4Changes) {
    auto modified = baseKeys;
    modified[k]   = v;
    const auto h  = hashOf(render(modified));
    ASSERT_TRUE(h) << k;
    EXPECT_NE(*h, *baseHash) << k;
  }
  auto lcbBase    = baseKeys;
  lcbBase["risk"] = "\"lcb\"";
  auto lcbC       = lcbBase;
  lcbC["c"]       = "2.5";
  EXPECT_NE(hashOf(render(lcbBase)), hashOf(render(lcbC)));

  // SGD fields on `ArbitrationPolicy` also participate in `policyHash()`.
  ArbitrationPolicy sgdA = d;
  sgdA.model             = "online_sgd";
  sgdA.eta0              = 0.1;
  sgdA.lambdaReg         = 1e-3;
  sgdA.weightClip        = 10.0;
  sgdA.featureClip       = 10.0;
  sgdA.warmupLabels      = 20;
  sgdA.abstainMinLabels  = 30;
  sgdA.abstainMargin     = 0.01;
  sgdA.features          = std::vector<std::string>{"age", "health_fraction"};
  sgdA.featureFloor      = 1e-6;
  const auto sgdHashA    = policyHash(sgdA);
  for (const auto mutate :
       {+[](ArbitrationPolicy &p) { p.eta0 = 0.2; },
        +[](ArbitrationPolicy &p) { p.lambdaReg = 1e-2; },
        +[](ArbitrationPolicy &p) { p.weightClip = 5.0; },
        +[](ArbitrationPolicy &p) { p.featureClip = 5.0; },
        +[](ArbitrationPolicy &p) { p.warmupLabels = 10; },
        +[](ArbitrationPolicy &p) { p.abstainMinLabels = 40; },
        +[](ArbitrationPolicy &p) { p.abstainMargin = 0.02; },
        +[](ArbitrationPolicy &p) { p.features->push_back("variance"); },
        +[](ArbitrationPolicy &p) { p.featureFloor = 1e-5; }}) {
    auto sgdB = sgdA;
    mutate(sgdB);
    EXPECT_NE(policyHash(sgdB), sgdHashA);
  }
}

TEST(VagentEpistemicPolicy, I4BetaKeysAndAsciiIdentifiersValidateBoundaries) {
  struct Case {
    const char *key;
    const char *value;
    bool accepted;
    const char *extraKey   = nullptr;
    const char *extraValue = nullptr;
  };
  const Case cases[] = {
      {"clock_skew", "1000000000000ms", true},
      {"clock_skew", "1000000000001ms", false},
      {"decay", "1ms", true},
      {"decay", "1000000000000ms", true},
      {"decay", "1000000000001ms", false},
      {"decay", "-1ms", false},
      {"alignment", "1000000000000ms", true},
      {"alignment", "1000000000001ms", false},
      {"score_tolerance", "1e-9", true},
      {"score_tolerance", "1e12", true},
      {"risk", "\"mean\"", true},
      {"risk", "\"lcb\"", true},
      {"risk", "\"median\"", false},
      // `c` is statically refused under `mean` (both explicit and default).
      {"c", "1.0", false},
      {"c", "1.0", false, "risk", "\"mean\""},
      // A16 `c` in [0, 1e6] under `lcb`.
      {"c", "0", true, "risk", "\"lcb\""},
      {"c", "1e6", true, "risk", "\"lcb\""},
      {"c", "-1e-9", false, "risk", "\"lcb\""},
      {"c", "1000000.1", false, "risk", "\"lcb\""},
      // A16 `epsilon_w` in [1e-300, 0.5).
      {"epsilon_w", "1e-300", true},
      {"epsilon_w", "0.499999999", true},
      {"epsilon_w", "0.5", false},
      {"epsilon_w", "0.9", false},
      {"epsilon_w", "0", false},
      {"epsilon_w", "1e-301", false},
      {"epsilon_w", "-1e-6", false},
      // `epsilon_floor` in (0, 1].
      {"epsilon_floor", "1e-300", true},
      {"epsilon_floor", "1.0", true},
      {"epsilon_floor", "0", false},
      {"epsilon_floor", "-0.1", false},
      {"epsilon_floor", "1.000001", false},
      // `feedback_horizon` in (0, 1e12] ms.
      {"feedback_horizon", "1ms", true},
      {"feedback_horizon", "1000000000000ms", true},
      {"feedback_horizon", "0ms", false},
      {"feedback_horizon", "-1ms", false},
      {"feedback_horizon", "1000000000001ms", false},
      // `alternative_set`: "open" or "functional_exhaustive".
      {"alternative_set", "\"open\"", true},
      {"alternative_set", "\"functional_exhaustive\"", true},
      {"alternative_set", "\"closed\"", false},
      // ASCII identifier validation (0x21..0x7E) on `frame` and `units`.
      {"frame", "\"!\"", true},
      {"frame", "\"~\"", true},
      {"frame", "\"a b\"", false},
      {"frame", "\"a\\tb\"", false},
      {"frame", "\"a\\nb\"", false},
      {"units", "\"!\"", true},
      {"units", "\"~\"", true},
      {"units", "\"m s\"", false},
      {"units", "\"m\\ts\"", false},
  };
  for (const auto &c : cases) {
    auto keys   = fullPolicy();
    keys[c.key] = c.value;
    if (c.extraKey) keys[c.extraKey] = c.extraValue;
    const auto source = render(keys);
    if (c.accepted) {
      EXPECT_TRUE(checkSource(source)) << c.key << "=" << c.value;
    } else {
      EXPECT_TRUE(refuses(source, CheckErrorCode::InvalidEpistemicPolicy))
          << c.key << "=" << c.value;
    }
  }

  // Non-ASCII and DEL bytes on `frame` and `units`.
  for (const std::string &badIdent :
       {std::string(""), std::string("a b"), std::string(1, '\x7f'),
        std::string(1, '\x80')}) {
    for (const char *field : {"frame", "units"}) {
      auto clause = baseClause(std::string(kBetaReputationModel), true);
      setArg(clause, strArg(field, badIdent));
      const auto res = checkArbitrationPolicy(clause, true);
      ASSERT_FALSE(res) << field;
      EXPECT_TRUE(hasIssueFor(res.error(), field)) << field;
    }
  }
}

TEST(VagentEpistemicPolicy, AllNumericKeysRejectNanAndInfinity) {
  const double nan  = std::numeric_limits<double>::quiet_NaN();
  const double pinf = std::numeric_limits<double>::infinity();
  const double ninf = -std::numeric_limits<double>::infinity();
  for (const double bad : {nan, pinf, ninf}) {
    for (const char *key :
         {"min_confidence", "prior_alpha", "prior_beta", "score_tolerance",
          "epsilon_w", "epsilon_floor", "cluster_tolerance", "min_variance",
          "max_variance", "max_cluster_diameter", "max_slew", "innovation"}) {
      auto clause = baseClause(std::string(kBetaReputationModel), true);
      setArg(clause, numArg(key, bad));
      const auto res = checkArbitrationPolicy(clause, true);
      ASSERT_FALSE(res) << key;
      EXPECT_TRUE(hasIssueFor(res.error(), key)) << key;
    }
    {
      auto clause = baseClause(std::string(kBetaReputationModel), true);
      setArg(clause, strArg("risk", "lcb"));
      setArg(clause, numArg("c", bad));
      const auto res = checkArbitrationPolicy(clause, true);
      ASSERT_FALSE(res);
      EXPECT_TRUE(hasIssueFor(res.error(), "`c`"));
    }
    for (const char *sgdKey :
         {"eta0", "lambda_reg", "weight_clip", "feature_clip", "warmup_labels",
          "abstain_min_labels", "abstain_margin", "feature_floor"}) {
      auto clause = baseClause(std::string(kOnlineSgdModel), true);
      setArg(clause, numArg(sgdKey, bad));
      const auto res = checkArbitrationPolicy(clause, true);
      ASSERT_FALSE(res) << sgdKey;
      EXPECT_TRUE(hasIssueFor(res.error(), sgdKey)) << sgdKey;
    }
  }
}

TEST(VagentEpistemicPolicy, SgdKeysAndFeaturesValidateStaticallyAndStayGated) {
  // 1. Every SGD-only key is statically refused under `beta_reputation`.
  const std::vector<std::pair<std::string, std::string>> sgdArgs{
      {"eta0", "0.1"},
      {"lambda_reg", "1e-3"},
      {"weight_clip", "10.0"},
      {"feature_clip", "10.0"},
      {"warmup_labels", "20"},
      {"abstain_min_labels", "30"},
      {"abstain_margin", "0.01"},
      {"features", "[\"age\", \"health_fraction\"]"},
      {"feature_floor", "1e-6"},
  };
  for (const auto &[k, v] : sgdArgs) {
    auto keys = fullPolicy();
    keys[k]   = v;
    EXPECT_TRUE(refuses(render(keys), CheckErrorCode::InvalidEpistemicPolicy))
        << k;
  }

  // `online_sgd` itself is statically refused until I5-4, even via source.
  {
    auto keys     = fullPolicy();
    keys["model"] = "\"online_sgd\"";
    EXPECT_TRUE(refuses(render(keys), CheckErrorCode::InvalidEpistemicPolicy));
  }

  // 2. Parse `features: [...]` as a TextList in vagent source, and check bad
  // list syntax/types.
  {
    auto keys        = fullPolicy();
    keys["model"]    = "\"online_sgd\"";
    keys["features"] = "[\"age\", \"variance\", \"health_fraction\"]";
    auto unit        = parseUnit(render(keys));
    ASSERT_TRUE(unit) << formatParseError(unit.error());
    const auto *pred = std::get_if<PredicateDecl>(&unit->decls.front());
    ASSERT_NE(pred, nullptr);
    ASSERT_TRUE(pred->arbitration);
    const auto it =
        std::ranges::find(pred->arbitration->args, "features", &PolicyArg::key);
    ASSERT_NE(it, pred->arbitration->args.end());
    EXPECT_TRUE(it->isList);
    ASSERT_EQ(it->listValues.size(), 3U);
    EXPECT_EQ(it->listValues[0].text, "age");
    EXPECT_EQ(it->listValues[1].text, "variance");
    EXPECT_EQ(it->listValues[2].text, "health_fraction");

    // Checked errors: `online_sgd` gate only, no SGD validation issues.
    const auto checked = check(*unit);
    ASSERT_FALSE(checked);
    ASSERT_EQ(checked.error().size(), 1U);
    EXPECT_EQ(checked.error()[0].code, CheckErrorCode::InvalidEpistemicPolicy);
    EXPECT_NE(checked.error()[0].message.find("online_sgd"), std::string::npos);

    // Non-string list element and scalar string are refused.
    keys["features"] = "[1, 2]";
    EXPECT_TRUE(refuses(render(keys), CheckErrorCode::InvalidEpistemicPolicy));
    keys["features"] = "\"age\"";
    EXPECT_TRUE(refuses(render(keys), CheckErrorCode::InvalidEpistemicPolicy));
    // Negative list fails parse.
    keys["features"] = "-[\"age\"]";
    EXPECT_FALSE(parseUnit(render(keys)));
  }

  // 3. Direct SGD validation tests (checking exact issue sets before I5-4
  // gate).
  const auto issuesFor = [](const ArbitrationClause &clause) {
    const auto res = checkArbitrationPolicy(clause, true);
    EXPECT_FALSE(res);
    return res ? std::vector<PolicyIssue>{} : res.error();
  };

  // Valid defaults and boundary `eta0 = 0.5, lambda_reg = 2.0` -> ONLY the
  // `online_sgd` gate issue!
  {
    const auto issues = issuesFor(baseClause(std::string(kOnlineSgdModel)));
    ASSERT_EQ(issues.size(), 1U);
    EXPECT_NE(issues[0].message.find("online_sgd"), std::string::npos);
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, numArg("eta0", 0.5));
    setArg(clause, numArg("lambda_reg", 2.0));
    const auto issues = issuesFor(clause);
    ASSERT_EQ(issues.size(), 1U) << issues.back().message;
    EXPECT_NE(issues[0].message.find("online_sgd"), std::string::npos);
  }

  // Cross-field stability `eta0 * lambda_reg <= 1.0`: `eta0 = 10, lambda_reg =
  // 1` must be refused, and `lambda_reg = 0` must be refused!
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, numArg("eta0", 10.0));
    setArg(clause, numArg("lambda_reg", 1.0));
    const auto issues = issuesFor(clause);
    EXPECT_TRUE(hasIssueFor(issues, "eta0 * lambda_reg <= 1.0"));
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, numArg("lambda_reg", 0.0));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "lambda_reg"));
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, numArg("eta0", 1e-7));
    setArg(clause, numArg("lambda_reg", 1e6));
    EXPECT_EQ(issuesFor(clause).size(), 1U);
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, numArg("lambda_reg", 1e6 + 1.0));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "lambda_reg"));
  }

  // Remaining SGD numeric keys & boundaries.
  for (const auto &[key, good, bad] :
       std::vector<std::tuple<std::string, double, double>>{
           {"eta0", 10.0, 10.0001},
           {"eta0", 1e-9, 0.0},
           {"weight_clip", 1e3, 1e3 + 0.1},
           {"weight_clip", 1e-6, 0.0},
           {"feature_clip", 1e3, 1e3 + 0.1},
           {"feature_clip", 1e-6, 0.0},
           {"abstain_margin", 0.0, -0.001},
           {"abstain_margin", 10.0, 10.001},
           {"feature_floor", 1.0, 1.0001},
           {"feature_floor", 1e-9, 0.0},
       }) {
    auto goodClause = baseClause(std::string(kOnlineSgdModel));
    setArg(goodClause, numArg(key, good));
    EXPECT_EQ(issuesFor(goodClause).size(), 1U) << key << "=" << good;
    auto badClause = baseClause(std::string(kOnlineSgdModel));
    setArg(badClause, numArg(key, bad));
    EXPECT_TRUE(hasIssueFor(issuesFor(badClause), key)) << key << "=" << bad;
  }

  // `warmup_labels` and `abstain_min_labels` integer & cross-field rules.
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, intArg("warmup_labels", 1));
    setArg(clause, intArg("abstain_min_labels", 1));
    EXPECT_EQ(issuesFor(clause).size(), 1U);
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, intArg("warmup_labels", 1'000'000));
    setArg(clause, intArg("abstain_min_labels", 1'000'000));
    EXPECT_EQ(issuesFor(clause).size(), 1U);
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, intArg("warmup_labels", 0));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "warmup_labels"));
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, numArg("warmup_labels", 1.5));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "warmup_labels"));
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, intArg("warmup_labels", 50)); // default abstain is 30 < 50
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "abstain_min_labels"));
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, numArg("abstain_min_labels", 30.5));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "abstain_min_labels"));
  }
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, intArg("abstain_min_labels", 1'000'001));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "abstain_min_labels"));
  }

  // `features` TextList bounds: 0..16 distinct ASCII identifiers.
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, listArg("features", {}));
    EXPECT_EQ(issuesFor(clause).size(), 1U);

    std::vector<std::string> sixteen;
    for (int i = 0; i < 16; ++i) sixteen.push_back("f" + std::to_string(i));
    setArg(clause, listArg("features", sixteen));
    EXPECT_EQ(issuesFor(clause).size(), 1U);

    sixteen.push_back("f16");
    setArg(clause, listArg("features", sixteen));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "features"));

    setArg(clause, listArg("features", {"a", "a"}));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "duplicate"));

    for (const std::string &badFeat :
         {std::string(""), std::string("bad space"), std::string(1, '\x7f'),
          std::string(1, '\x80')}) {
      setArg(clause, listArg("features", {badFeat}));
      EXPECT_TRUE(hasIssueFor(issuesFor(clause), "ASCII identifier"));
    }
  }

  // `risk: "lcb"` cannot be paired with `online_sgd`.
  {
    auto clause = baseClause(std::string(kOnlineSgdModel));
    setArg(clause, strArg("risk", "lcb"));
    EXPECT_TRUE(hasIssueFor(issuesFor(clause), "`risk`"));
  }
}

TEST(VagentEpistemicPolicy, ExtendedDomainPolicyMasterEnforcesInvariants) {
  constexpr std::string_view source = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.7,
    prior_alpha: 1, prior_beta: 1.5, clock: "actor_mapped", max_age: 3s,
    risk: "lcb", c: 2.5, epsilon_w: 1e-5, epsilon_floor: 0.02,
    feedback_horizon: 4s, alternative_set: "functional_exhaustive",
    cluster_tolerance: 0.25, frame: "map_enu", units: "metres",
    min_variance: 0.0001, max_variance: 100.0)
agent A { var n: Int := 0 }
)vagent";
  auto program                      = CompiledProgram::fromSource(source);
  ASSERT_TRUE(program) << program.error();
  LocalHost host(std::move(*program));
  const auto pid = host.launch("A", "a");
  ASSERT_TRUE(pid);
  host.pump();
  const auto *context = host.executor().context(*pid);
  const auto agent    = host.executor().agentCell(*pid);
  ASSERT_TRUE(context && agent);
  auto &arena     = const_cast<zigzag::ArenaManifold &>(context->arena);
  const auto dims = registerDimensions(arena);
  std::optional<zigzag::CellRef> predicate;
  for (const auto cell : zigzag::rankAfter(arena, *agent, dims.belief))
    if (arena.textOf(cell) == "at") predicate = cell;
  ASSERT_TRUE(predicate);
  const auto master = arena.linked(*predicate, dims.epistemic);
  ASSERT_TRUE(master);
  EXPECT_EQ(arena.textOf(*master), kEpistemicPolicyRecordName);

  std::map<std::string, zigzag::CellRef> fields;
  std::set<zigzag::CellRef> uniqueCells{*master};
  auto name = arena.linked(*master, context->core.dims().vars);
  while (name) {
    // 2.1-12: every field label and value owns its own cell.
    EXPECT_TRUE(uniqueCells.insert(*name).second);
    const auto value = arena.linked(*name, context->core.dims().values);
    ASSERT_TRUE(value);
    EXPECT_TRUE(uniqueCells.insert(*value).second);
    fields.emplace(arena.textOf(*name), *value);
    // 2.1-13: no JSON or bit-packed string metadata.
    const auto text = arena.textOf(*value);
    if (!text.empty() && text != "[]") {
      EXPECT_EQ(text.front(), text.front() == '{' ? '\0' : text.front());
    }
    name = arena.linked(*name, context->core.dims().vars);
  }
  EXPECT_EQ(arena.textOf(fields.at(std::string(kPolicyEncodingField))),
            "vagent-policy-3");
  EXPECT_EQ(arena.textOf(fields.at(std::string(kPolicyDomain))), "at");
  EXPECT_EQ(arena.asInt64(fields.at(std::string(kPolicyGroupEpoch))), 0);
  EXPECT_EQ(arena.textOf(fields.at(std::string(kPolicyGroups))), "[]");
  EXPECT_EQ(arena.textOf(fields.at("risk")), "lcb");
  EXPECT_DOUBLE_EQ(*arena.asDouble(fields.at("c")), 2.5);
  EXPECT_DOUBLE_EQ(*arena.asDouble(fields.at("epsilon_w")), 1e-5);
  EXPECT_DOUBLE_EQ(*arena.asDouble(fields.at("epsilon_floor")), 0.02);
  EXPECT_EQ(arena.asInt64(fields.at("feedback_horizon")), 4000);
  EXPECT_EQ(arena.textOf(fields.at("alternative_set")),
            "functional_exhaustive");
  EXPECT_FALSE(fields.contains("decay"));
}

} // namespace
