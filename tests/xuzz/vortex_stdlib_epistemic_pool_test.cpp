/**
 * @file vortex_stdlib_epistemic_pool_test.cpp
 * @brief P19 I4-3 bare-WorkerContext / VortexStdLib TSV vector, decision-guard,
 * and domain-refusal tests for `std:epistemic/{sum,n_eff,pool,at_least,
 * pool_guard}`.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

static_assert(FLT_EVAL_METHOD == 0,
              "I4-D1 requires IEEE binary64 without excess precision");

#ifndef VAGENT_EPISTEMIC_VECTORS_PATH
#define VAGENT_EPISTEMIC_VECTORS_PATH                                          \
  "tests/samples/vagent/epistemic_vectors.tsv"
#endif

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimVector;
using namespace zigzag::vortex;

constexpr double kUnitRoundoff = 0x1p-53;
constexpr double kDenormalPad  = 0x1p-1073;

struct VectorCase {
  std::string id;
  std::string routine;
  std::string kind;
  std::string range{"ok"};
  std::map<std::string, std::string> in;
  std::map<std::string, std::string> out;
  std::map<std::string, std::string> bound;
  std::map<std::string, std::string> bits;
  std::map<std::string, std::string> decision;
};

double parseDoubleExact(const std::string &s) {
  char *end      = nullptr;
  const double v = std::strtod(s.c_str(), &end);
  EXPECT_NE(end, s.c_str()) << "Failed to parse double from: " << s;
  return v;
}

std::vector<std::string> splitDelim(const std::string &s, char delim) {
  std::vector<std::string> out;
  std::istringstream ss(s);
  std::string tok;
  while (std::getline(ss, tok, delim)) {
    out.push_back(std::move(tok));
  }
  return out;
}

std::vector<double> parseDoubleList(const std::string &s, char delim) {
  std::vector<double> out;
  for (const auto &tok : splitDelim(s, delim)) {
    out.push_back(parseDoubleExact(tok));
  }
  return out;
}

std::vector<VectorCase> loadVectors(std::size_t &headerCaseCount) {
  std::ifstream in(VAGENT_EPISTEMIC_VECTORS_PATH);
  if (!in.is_open()) {
    ADD_FAILURE() << "Cannot open vector file: "
                  << VAGENT_EPISTEMIC_VECTORS_PATH;
    return {};
  }
  std::vector<VectorCase> cases;
  std::string line;
  bool first = true;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    if (first) {
      first = false;
      for (const auto &tok : splitDelim(line, '\t')) {
        if (tok.starts_with("cases=")) {
          headerCaseCount = static_cast<std::size_t>(std::stoul(tok.substr(6)));
        }
      }
      continue;
    }
    const auto cols = splitDelim(line, '\t');
    if (cols.size() < 4) continue;
    VectorCase rec;
    rec.id      = cols[0];
    rec.routine = cols[1];
    rec.kind    = cols[2];
    for (std::size_t i = 3; i < cols.size(); ++i) {
      const auto eq = cols[i].find('=');
      if (eq == std::string::npos) continue;
      const std::string key = cols[i].substr(0, eq);
      const std::string val = cols[i].substr(eq + 1);
      if (key == "range") {
        rec.range = val;
        continue;
      }
      const auto dot = key.find('.');
      if (dot == std::string::npos) continue;
      const std::string sec  = key.substr(0, dot);
      const std::string name = key.substr(dot + 1);
      if (sec == "in")
        rec.in.emplace(name, val);
      else if (sec == "out")
        rec.out.emplace(name, val);
      else if (sec == "bound")
        rec.bound.emplace(name, val);
      else if (sec == "bits")
        rec.bits.emplace(name, val);
      else if (sec == "decision")
        rec.decision.emplace(name, val);
    }
    cases.push_back(std::move(rec));
  }
  return cases;
}

struct EpistemicPoolEnv {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};

  CellRef makeScopeList(const std::vector<CellRef> &items) {
    const CellRef root = arena.makeCell("[]");
    CellRef tail       = root;
    bool first         = true;
    for (const CellRef item : items) {
      zigzag::expectWritten(
          arena.link(tail, first ? core.dims().grab : core.dims().step,
                     DimVector::POS, item));
      tail  = item;
      first = false;
    }
    return root;
  }

  CellRef makeScopeRecord(
      std::string_view tag,
      std::initializer_list<std::pair<std::string_view, CellRef>> fields) {
    const CellRef root   = arena.makeCell(tag);
    const CellRef marker = arena.makeCell("");
    zigzag::expectWritten(
        arena.link(root, core.dims().vars, DimVector::POS, marker));
    CellRef tail = marker;
    for (const auto &[name, val] : fields) {
      const CellRef f = arena.makeCell(name);
      zigzag::expectWritten(
          arena.link(tail, core.dims().vars, DimVector::POS, f));
      zigzag::expectWritten(
          arena.link(f, core.dims().values, DimVector::POS, val));
      tail = f;
    }
    return root;
  }

  CellRef makeFloatList(const std::vector<double> &xs) {
    std::vector<CellRef> items;
    items.reserve(xs.size());
    for (const double v : xs) {
      items.push_back(arena.makeScalarCell(v));
    }
    return makeScopeList(items);
  }

  CellRef makePoolGroups(
      const std::vector<std::pair<double, std::vector<double>>> &groups) {
    std::vector<CellRef> groupCells;
    groupCells.reserve(groups.size());
    for (const auto &[rho, weights] : groups) {
      std::vector<CellRef> memberCells;
      memberCells.reserve(weights.size());
      for (const double w : weights) {
        memberCells.push_back(makeScopeRecord(
            "PoolMember", {{"w", arena.makeScalarCell(w)},
                           {"one_minus_w", arena.makeScalarCell(1.0 - w)}}));
      }
      groupCells.push_back(makeScopeRecord(
          "PoolGroup", {{"rho", arena.makeScalarCell(rho)},
                        {"members", makeScopeList(memberCells)}}));
    }
    return makeScopeList(groupCells);
  }
};

TEST(VortexStdLibEpistemicPoolTest, BootstrapRegistersPoolSymbols) {
  EpistemicPoolEnv env;
  EXPECT_FALSE(env.stdlib.hasEpistemic("std:epistemic/pool"));
  env.stdlib.bootstrapEpistemic();

  for (const std::string_view sym :
       {"std:epistemic/sum", "std:epistemic/n_eff", "std:epistemic/pool",
        "std:epistemic/at_least", "std:epistemic/pool_guard"}) {
    EXPECT_TRUE(env.stdlib.hasEpistemic(sym)) << "Missing symbol: " << sym;
  }
}

TEST(VortexStdLibEpistemicPoolTest, I4D1CommittedTsvSumAndPoolVectors) {
  std::size_t headerCases = 0;
  const auto cases        = loadVectors(headerCases);
  ASSERT_EQ(headerCases, 704u);
  ASSERT_EQ(cases.size(), 704u);

  EpistemicPoolEnv env;
  env.stdlib.bootstrapEpistemic();

  std::size_t sumCount  = 0;
  std::size_t poolCount = 0;

  auto checkOutputs = [&](const VectorCase &vc,
                          const std::map<std::string, double> &got) {
    if (vc.range == "ok") {
      for (const auto &[k, val] : got) {
        EXPECT_TRUE(std::isfinite(val))
            << vc.id << " output " << k << " non-finite";
      }
    }
    for (const auto &[k, hexBits] : vc.bits) {
      const double expected = parseDoubleExact(hexBits);
      ASSERT_TRUE(got.contains(k)) << vc.id << " missing bits output " << k;
      EXPECT_EQ(std::bit_cast<std::uint64_t>(got.at(k)),
                std::bit_cast<std::uint64_t>(expected))
          << vc.id << " T0 bit mismatch on " << k;
    }
    for (const auto &[k, refStr] : vc.out) {
      ASSERT_TRUE(got.contains(k)) << vc.id << " missing output " << k;
      const double refd  = parseDoubleExact(refStr);
      const double bound = parseDoubleExact(vc.bound.at(k));
      const double err   = std::abs(got.at(k) - refd);
      const double allowed =
          bound + kUnitRoundoff * std::abs(refd) + kDenormalPad;
      EXPECT_LE(err, allowed) << vc.id << " output " << k << " err=" << err
                              << " allowed=" << allowed;
    }
  };

  for (const auto &vc : cases) {
    if (vc.routine == "sum") {
      ++sumCount;
      const auto xs       = parseDoubleList(vc.in.at("x"), ';');
      const CellRef listR = env.makeFloatList(xs);
      const auto res      = env.stdlib.callEpistemicEx(
          "std:epistemic/sum", {static_cast<std::int64_t>(listR)}, 100'000,
          listR);
      ASSERT_TRUE(res.ok) << vc.id << " status=" << res.status;
      ASSERT_EQ(res.values.size(), 1u) << vc.id;
      checkOutputs(vc, {{"sum", std::get<double>(res.values[0])}});

      double sumAbsX = 0.0;
      for (const double x : xs) sumAbsX += std::abs(x);
      const double n      = static_cast<double>(xs.size());
      const double sumRef = parseDoubleExact(vc.out.at("sum"));
      const double floor =
          (vc.range.find("subnormal") != std::string::npos) ? 0x1p-1070 : 0.0;
      const double capSum =
          2.0 * kUnitRoundoff * std::abs(sumRef) +
          2.0 * n * n * (kUnitRoundoff * kUnitRoundoff) * sumAbsX + floor;
      // `bound` in the TSV is formatted to 4 significant digits while for
      // `sum` the I4-D1 §3.1 cap equals the exact bound.
      EXPECT_LE(parseDoubleExact(vc.bound.at("sum")), capSum * (1.0 + 1.0e-3))
          << vc.id;
      continue;
    }

    if (vc.routine == "pool") {
      ++poolCount;
      const auto rawGroups = splitDelim(vc.in.at("w"), ';');
      const auto rhos      = parseDoubleList(vc.in.at("rho"), ';');
      const double eps     = parseDoubleExact(vc.in.at("eps"));
      ASSERT_EQ(rawGroups.size(), rhos.size()) << vc.id;

      std::vector<std::pair<double, std::vector<double>>> groups;
      groups.reserve(rawGroups.size());
      for (std::size_t g = 0; g < rawGroups.size(); ++g) {
        groups.emplace_back(rhos[g], parseDoubleList(rawGroups[g], ','));
      }
      const CellRef groupsR = env.makePoolGroups(groups);
      const auto res        = env.stdlib.callEpistemicEx(
          "std:epistemic/pool", {static_cast<std::int64_t>(groupsR), eps},
          100'000, groupsR);
      ASSERT_TRUE(res.ok) << vc.id << " status=" << res.status;
      ASSERT_EQ(res.values.size(), 5u) << vc.id;

      const double sVal    = std::get<double>(res.values[0]);
      const double wVal    = std::get<double>(res.values[1]);
      const double wcVal   = std::get<double>(res.values[2]);
      const double aVal    = std::get<double>(res.values[3]);
      const double neffVal = std::get<double>(res.values[4]);
      checkOutputs(vc, {{"s", sVal}, {"W", wVal}, {"one_minus_W", wcVal}});

      const double floor =
          (vc.range.find("subnormal") != std::string::npos) ? 0x1p-1070 : 0.0;
      const double capS  = 16.0 * kUnitRoundoff * aVal;
      const double refW  = parseDoubleExact(vc.out.at("W"));
      const double refWc = parseDoubleExact(vc.out.at("one_minus_W"));
      const double m     = std::min(refW, refWc);
      const double cs    = capS * (1.0 + capS);
      const double capW = (refW <= refWc ? 1.5 : 1.0) * m * cs + 0x1p-49 * refW;
      const double capWc =
          (refWc <= refW ? 1.5 : 1.0) * m * cs + 0x1p-49 * refWc;
      EXPECT_LE(parseDoubleExact(vc.bound.at("s")), capS + floor) << vc.id;
      EXPECT_LE(parseDoubleExact(vc.bound.at("W")), capW + floor) << vc.id;
      EXPECT_LE(parseDoubleExact(vc.bound.at("one_minus_W")), capWc + floor)
          << vc.id;

      ASSERT_EQ(vc.decision.at("name"), "min_confidence") << vc.id;
      const double theta    = parseDoubleExact(vc.decision.at("threshold"));
      const auto atLeastRes = env.stdlib.callEpistemicEx(
          "std:epistemic/at_least", {wVal, wcVal, theta});
      ASSERT_TRUE(atLeastRes.ok) << vc.id << " status=" << atLeastRes.status;
      const bool passed = std::get<bool>(atLeastRes.values[0]);

      const auto guardRes = env.stdlib.callEpistemicEx(
          "std:epistemic/pool_guard",
          {wVal, wcVal, theta, aVal, neffVal, false});
      ASSERT_TRUE(guardRes.ok) << vc.id << " status=" << guardRes.status;
      ASSERT_EQ(guardRes.values.size(), 4u) << vc.id;
      const double gotGuard = std::get<double>(guardRes.values[1]);
      const bool marginal   = std::get<bool>(guardRes.values[3]);

      const double refGuard = parseDoubleExact(vc.decision.at("guard"));
      EXPECT_NEAR(gotGuard, refGuard, refGuard * 1.0e-3) << vc.id;

      const auto &cls = vc.decision.at("class");
      if (cls == "firm") {
        EXPECT_FALSE(marginal) << vc.id;
        EXPECT_EQ(passed, vc.decision.at("outcome") == "True") << vc.id;
      } else {
        ASSERT_EQ(cls, "marginal") << vc.id;
        EXPECT_TRUE(marginal) << vc.id;
      }
    }
  }

  EXPECT_EQ(sumCount, 27u);
  EXPECT_EQ(poolCount, 59u);
}

TEST(VortexStdLibEpistemicPoolTest, PoolingBehavioralAndDecisionInvariants) {
  EpistemicPoolEnv env;
  env.stdlib.bootstrapEpistemic();

  // nEff exact endpoints (rho = 0 -> g, rho = 1 -> 1).
  {
    const auto r0 = env.stdlib.callEpistemic("std:epistemic/n_eff", {5.0, 0.0});
    const auto r1 = env.stdlib.callEpistemic("std:epistemic/n_eff", {5.0, 1.0});
    ASSERT_EQ(r0.size(), 1u);
    ASSERT_EQ(r1.size(), 1u);
    EXPECT_EQ(std::bit_cast<std::uint64_t>(std::get<double>(r0[0])),
              std::bit_cast<std::uint64_t>(5.0));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(std::get<double>(r1[0])),
              std::bit_cast<std::uint64_t>(1.0));
  }

  // rho = 1: adding a weaker corroborator (0.55) lowers the group's warrant.
  {
    const CellRef gSingle = env.makePoolGroups({{1.0, {0.9}}});
    const CellRef gTwo    = env.makePoolGroups({{1.0, {0.9, 0.55}}});
    const auto rSingle    = env.stdlib.callEpistemicEx(
        "std:epistemic/pool", {static_cast<std::int64_t>(gSingle), 1.0e-6},
        100'000, gSingle);
    const auto rTwo = env.stdlib.callEpistemicEx(
        "std:epistemic/pool", {static_cast<std::int64_t>(gTwo), 1.0e-6},
        100'000, gTwo);
    ASSERT_TRUE(rSingle.ok) << "rSingle status=" << rSingle.status;
    ASSERT_TRUE(rTwo.ok) << "rTwo status=" << rTwo.status;
    ASSERT_EQ(rSingle.values.size(), 5u);
    ASSERT_EQ(rTwo.values.size(), 5u);
    EXPECT_LT(std::get<double>(rTwo.values[1]),
              std::get<double>(rSingle.values[1]));
  }

  // at_least preserves full resolution near W = 1 via the complement side.
  {
    const double w  = 1.0 - 1.0e-12;
    const double wc = 1.0e-12;
    const auto fRes = env.stdlib.callEpistemic("std:epistemic/at_least",
                                               {w, wc, 1.0 - 5.0e-13});
    const auto tRes = env.stdlib.callEpistemic("std:epistemic/at_least",
                                               {w, wc, 1.0 - 2.0e-12});
    ASSERT_EQ(fRes.size(), 1u);
    ASSERT_EQ(tRes.size(), 1u);
    EXPECT_FALSE(std::get<bool>(fRes[0]));
    EXPECT_TRUE(std::get<bool>(tRes[0]));
  }

  // pool_guard with has_decay = true adds 2^-48 * n_eff to b_s, and boundary
  // thresholds (0, 1, 1e-320) do not trap.
  {
    const auto noDec = env.stdlib.callEpistemicEx(
        "std:epistemic/pool_guard", {0.8, 0.2, 0.5, 10.0, 4.0, false});
    const auto withDec = env.stdlib.callEpistemicEx(
        "std:epistemic/pool_guard", {0.8, 0.2, 0.5, 10.0, 4.0, true});
    ASSERT_TRUE(noDec.ok);
    ASSERT_TRUE(withDec.ok);
    EXPECT_DOUBLE_EQ(std::get<double>(withDec.values[0]) -
                         std::get<double>(noDec.values[0]),
                     0x1p-48 * 4.0);

    for (const double th : {0.0, 1.0, 1.0e-320}) {
      const auto edge = env.stdlib.callEpistemicEx(
          "std:epistemic/pool_guard", {0.5, 0.5, th, 2.0, 1.0, false});
      ASSERT_TRUE(edge.ok) << "theta=" << th << " status=" << edge.status;
      EXPECT_FALSE(std::get<bool>(edge.values[3]));
    }
  }
}

TEST(VortexStdLibEpistemicPoolTest, DomainAndNumericRefusalsAndCleanPins) {
  EpistemicPoolEnv env;
  env.stdlib.bootstrapEpistemic();

  const double inf    = std::numeric_limits<double>::infinity();
  const double nan    = std::numeric_limits<double>::quiet_NaN();
  const double dblMax = std::numeric_limits<double>::max();

  auto assertCleanPins = [&] {
    EXPECT_TRUE(zigzag::rankAfter(env.arena, env.core.home(),
                                  env.core.dims().pinningCursors)
                    .empty());
  };

  // Empty sum list -> 0.0.
  {
    const CellRef emptyList = env.makeFloatList({});
    const auto res          = env.stdlib.callEpistemicEx(
        "std:epistemic/sum", {static_cast<std::int64_t>(emptyList)}, 100'000,
        emptyList);
    ASSERT_TRUE(res.ok) << res.status;
    EXPECT_EQ(std::bit_cast<std::uint64_t>(std::get<double>(res.values[0])),
              std::bit_cast<std::uint64_t>(0.0));
    assertCleanPins();
  }

  // Non-finite element in sum list -> refuse_InvalidEpistemicState.
  for (const double bad : {inf, nan}) {
    const CellRef badList = env.makeFloatList({1.0, bad});
    const auto res        = env.stdlib.callEpistemicEx(
        "std:epistemic/sum", {static_cast<std::int64_t>(badList)}, 100'000,
        badList);
    EXPECT_FALSE(res.ok);
    EXPECT_EQ(res.status, "refuse_InvalidEpistemicState");
    assertCleanPins();
  }

  // Overflow in sum -> refuse_EpistemicNumericFault.
  {
    const CellRef ovList = env.makeFloatList({dblMax, dblMax});
    const auto res       = env.stdlib.callEpistemicEx(
        "std:epistemic/sum", {static_cast<std::int64_t>(ovList)}, 100'000,
        ovList);
    EXPECT_FALSE(res.ok);
    EXPECT_EQ(res.status, "refuse_EpistemicNumericFault");
    EXPECT_FALSE(res.scopedRefusal.has_value());
    assertCleanPins();
  }

  // n_eff domain checks.
  for (const auto &[g, rho] : std::vector<std::pair<double, double>>{
           {0.5, 0.0}, {1.0, -0.1}, {1.0, 1.1}, {inf, 0.5}, {2.0, nan}}) {
    const auto res =
        env.stdlib.callEpistemicEx("std:epistemic/n_eff", {g, rho});
    EXPECT_FALSE(res.ok);
    EXPECT_EQ(res.status, "refuse_InvalidEpistemicState");
    assertCleanPins();
  }

  // pool domain checks: empty groups, empty group, bad rho, bad w, bad eps.
  {
    const CellRef emptyGroups = env.makePoolGroups({});
    const auto r1             = env.stdlib.callEpistemicEx(
        "std:epistemic/pool", {static_cast<std::int64_t>(emptyGroups), 1.0e-6},
        100'000, emptyGroups);
    EXPECT_FALSE(r1.ok);
    EXPECT_EQ(r1.status, "refuse_InvalidEpistemicState");
    assertCleanPins();

    const CellRef emptyMembers = env.makePoolGroups({{0.5, {}}});
    const auto r2              = env.stdlib.callEpistemicEx(
        "std:epistemic/pool", {static_cast<std::int64_t>(emptyMembers), 1.0e-6},
        100'000, emptyMembers);
    EXPECT_FALSE(r2.ok);
    EXPECT_EQ(r2.status, "refuse_InvalidEpistemicState");
    assertCleanPins();

    const CellRef badRho = env.makePoolGroups({{1.2, {0.5}}});
    const auto r3        = env.stdlib.callEpistemicEx(
        "std:epistemic/pool", {static_cast<std::int64_t>(badRho), 1.0e-6},
        100'000, badRho);
    EXPECT_FALSE(r3.ok);
    EXPECT_EQ(r3.status, "refuse_InvalidEpistemicState");
    assertCleanPins();

    const CellRef badW = env.makePoolGroups({{0.5, {1.1}}});
    const auto r4      = env.stdlib.callEpistemicEx(
        "std:epistemic/pool", {static_cast<std::int64_t>(badW), 1.0e-6},
        100'000, badW);
    EXPECT_FALSE(r4.ok);
    EXPECT_EQ(r4.status, "refuse_InvalidEpistemicState");
    assertCleanPins();

    const CellRef nonFiniteW = env.makePoolGroups({{0.5, {nan}}});
    const auto r5            = env.stdlib.callEpistemicEx(
        "std:epistemic/pool", {static_cast<std::int64_t>(nonFiniteW), 1.0e-6},
        100'000, nonFiniteW);
    EXPECT_FALSE(r5.ok);
    EXPECT_EQ(r5.status, "refuse_InvalidEpistemicState");
    assertCleanPins();

    const CellRef okGroups = env.makePoolGroups({{0.5, {0.8}}});
    for (const double badEps : {1.0e-301, 0.5, -1.0, inf, nan}) {
      const auto r6 = env.stdlib.callEpistemicEx(
          "std:epistemic/pool", {static_cast<std::int64_t>(okGroups), badEps},
          100'000, okGroups);
      EXPECT_FALSE(r6.ok);
      EXPECT_EQ(r6.status, "refuse_InvalidEpistemicState");
      assertCleanPins();
    }
  }

  // at_least and pool_guard domain checks.
  for (const auto &args :
       std::vector<std::vector<CellValue>>{{-0.1, 0.5, 0.5},
                                           {0.5, 1.1, 0.5},
                                           {0.5, 0.5, -0.01},
                                           {0.5, 0.5, 1.01}}) {
    const auto res = env.stdlib.callEpistemicEx("std:epistemic/at_least", args);
    EXPECT_FALSE(res.ok);
    EXPECT_EQ(res.status, "refuse_InvalidEpistemicState");
  }
  for (const auto &args :
       std::vector<std::vector<CellValue>>{{0.5, 0.5, 0.5, -1.0, 1.0, false},
                                           {0.5, 0.5, 0.5, 1.0, -0.1, false},
                                           {0.5, 0.5, 1.1, 1.0, 1.0, false}}) {
    const auto res =
        env.stdlib.callEpistemicEx("std:epistemic/pool_guard", args);
    EXPECT_FALSE(res.ok);
    EXPECT_EQ(res.status, "refuse_InvalidEpistemicState");
  }
}

bool vectorCaseMatches(const VectorCase &vc,
                       const std::map<std::string, double> &got) {
  if (vc.range == "ok") {
    for (const auto &[k, val] : got) {
      (void)k;
      if (!std::isfinite(val)) {
        return false;
      }
    }
  }
  for (const auto &[k, hexBits] : vc.bits) {
    const double expected = parseDoubleExact(hexBits);
    const auto it         = got.find(k);
    if (it == got.end()) {
      return false;
    }
    if (std::bit_cast<std::uint64_t>(it->second) !=
        std::bit_cast<std::uint64_t>(expected)) {
      return false;
    }
  }
  for (const auto &[k, refStr] : vc.out) {
    const auto it = got.find(k);
    if (it == got.end()) {
      return false;
    }
    const double refd  = parseDoubleExact(refStr);
    const double bound = parseDoubleExact(vc.bound.at(k));
    const double err   = std::abs(it->second - refd);
    const double allowed =
        bound + kUnitRoundoff * std::abs(refd) + kDenormalPad;
    if (!(err <= allowed)) {
      return false;
    }
  }
  return true;
}

double neumaierRef(const std::vector<double> &xs) {
  double s = 0.0;
  double c = 0.0;
  for (const double x : xs) {
    const double t = s + x;
    if (std::abs(s) >= std::abs(x)) {
      c += (s - t) + x;
    } else {
      c += (x - t) + s;
    }
    s = t;
  }
  return s + c;
}

TEST(VortexStdLibEpistemicPoolTest, I4D1MutantsAreKilledByCommittedTsvVectors) {
  std::size_t headerCases = 0;
  const auto cases        = loadVectors(headerCases);
  ASSERT_EQ(headerCases, 704u);
  ASSERT_EQ(cases.size(), 704u);

  EpistemicPoolEnv env;
  env.stdlib.bootstrapEpistemic();

  std::size_t killedSumPlain  = 0;
  std::size_t killedLogitDiff = 0;
  std::size_t killedEpsConst  = 0;

  for (const auto &vc : cases) {
    if (vc.routine == "sum") {
      const auto xs   = parseDoubleList(vc.in.at("x"), ';');
      double plainSum = 0.0;
      for (const double x : xs) {
        plainSum += x;
      }
      if (!vectorCaseMatches(vc, {{"sum", plainSum}})) {
        ++killedSumPlain;
      }
      continue;
    }

    if (vc.routine == "pool") {
      const auto rawGroups = splitDelim(vc.in.at("w"), ';');
      const auto rhos      = parseDoubleList(vc.in.at("rho"), ';');
      const double eps     = parseDoubleExact(vc.in.at("eps"));
      ASSERT_EQ(rawGroups.size(), rhos.size()) << vc.id;

      std::vector<std::pair<double, std::vector<double>>> groups;
      groups.reserve(rawGroups.size());
      for (std::size_t g = 0; g < rawGroups.size(); ++g) {
        groups.emplace_back(rhos[g], parseDoubleList(rawGroups[g], ','));
      }

      // Mutant: logit_diff inside pool (recomputes 1 - p instead of keeping q).
      std::vector<double> terms;
      terms.reserve(groups.size());
      for (const auto &[rho, weights] : groups) {
        std::vector<double> ells;
        ells.reserve(weights.size());
        for (const double wIn : weights) {
          double p         = wIn;
          const double qIn = 1.0 - wIn;
          if (p < eps) {
            p = eps;
          } else if (qIn < eps) {
            p = 1.0 - eps;
          }
          ells.push_back(std::log(p / (1.0 - p)));
        }
        const double n    = static_cast<double>(weights.size());
        const double nEff = n / (1.0 + (n - 1.0) * rho);
        terms.push_back(nEff * (neumaierRef(ells) / n));
      }
      const double sLogitDiff = neumaierRef(terms);
      const auto sigRes =
          env.stdlib.callEpistemicEx("std:epistemic/sigmoid", {sLogitDiff});
      if (!sigRes.ok ||
          !vectorCaseMatches(
              vc, {{"s", sLogitDiff},
                   {"W", std::get<double>(sigRes.values[0])},
                   {"one_minus_W", std::get<double>(sigRes.values[1])}})) {
        ++killedLogitDiff;
      }

      // Mutant: eps_const on pool (hardcodes eps = 1e-6 regardless of policy).
      const CellRef groupsR = env.makePoolGroups(groups);
      const auto epsRes     = env.stdlib.callEpistemicEx(
          "std:epistemic/pool", {static_cast<std::int64_t>(groupsR), 1.0e-6},
          100'000, groupsR);
      if (!epsRes.ok ||
          !vectorCaseMatches(
              vc, {{"s", std::get<double>(epsRes.values[0])},
                   {"W", std::get<double>(epsRes.values[1])},
                   {"one_minus_W", std::get<double>(epsRes.values[2])}})) {
        ++killedEpsConst;
      }
    }
  }

  std::printf("I4-3 mutant kills: sum_plain=%zu logit_diff(pool)=%zu "
              "eps_const(pool)=%zu\n",
              killedSumPlain, killedLogitDiff, killedEpsConst);

  EXPECT_GT(killedSumPlain, 0u);
  EXPECT_GT(killedLogitDiff, 0u);
  EXPECT_GT(killedEpsConst, 0u);
}

TEST(VortexStdLibEpistemicPoolTest, CanonicalOrderIsPermutationInvariant) {
  EpistemicPoolEnv env;
  env.stdlib.bootstrapEpistemic();

  struct ArrivalSource {
    std::string groupId;
    double rho;
    std::string principal;
    std::string eventId;
    double w;
  };

  auto canonicalizeGroups = [](std::vector<ArrivalSource> arrivals) {
    std::sort(arrivals.begin(), arrivals.end(),
              [](const ArrivalSource &a, const ArrivalSource &b) {
                return std::tie(a.groupId, a.principal, a.eventId) <
                       std::tie(b.groupId, b.principal, b.eventId);
              });
    std::vector<std::pair<double, std::vector<double>>> groups;
    std::string curGroup;
    for (const auto &src : arrivals) {
      if (groups.empty() || src.groupId != curGroup) {
        curGroup = src.groupId;
        groups.emplace_back(src.rho, std::vector<double>{src.w});
      } else {
        groups.back().second.push_back(src.w);
      }
    }
    return groups;
  };

  const std::vector<ArrivalSource> baseline = {
      {"grp_a", 0.25, "p_alice", "ev_01", 0.999999999999},
      {"grp_a", 0.25, "p_bob", "ev_02", 0.500000000001},
      {"grp_a", 0.25, "p_carol", "ev_03", 0.000123456789},
      {"grp_b", 0.60, "p_alice", "ev_04", 0.875},
      {"grp_b", 0.60, "p_dave", "ev_05", 0.125},
      {"grp_c", 0.00, "p_erin", "ev_06", 0.9999},
      {"grp_c", 0.00, "p_frank", "ev_07", 0.000100000000001},
      {"grp_c", 0.00, "p_grace", "ev_08", 0.6180339887498949},
      {"grp_d", 1.00, "p_heidi", "ev_09", 0.92},
      {"grp_d", 1.00, "p_ivan", "ev_10", 0.37},
  };

  const auto runPool =
      [&](const std::vector<std::pair<double, std::vector<double>>> &groups) {
        const CellRef groupsR = env.makePoolGroups(groups);
        const auto res        = env.stdlib.callEpistemicEx(
            "std:epistemic/pool", {static_cast<std::int64_t>(groupsR), 1.0e-9},
            100'000, groupsR);
        EXPECT_TRUE(res.ok) << res.status;
        EXPECT_EQ(res.values.size(), 5u);
        return std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>{
            std::bit_cast<std::uint64_t>(std::get<double>(res.values[0])),
            std::bit_cast<std::uint64_t>(std::get<double>(res.values[1])),
            std::bit_cast<std::uint64_t>(std::get<double>(res.values[2]))};
      };

  const auto expectedBits = runPool(canonicalizeGroups(baseline));

  std::vector<std::vector<ArrivalSource>> perms;
  {
    auto p1 = baseline;
    std::reverse(p1.begin(), p1.end());
    perms.push_back(std::move(p1));
  }
  {
    auto p2 = baseline;
    std::rotate(p2.begin(), p2.begin() + 4, p2.end());
    perms.push_back(std::move(p2));
  }
  {
    // Interleave groups and reverse intra-group members.
    std::vector<ArrivalSource> p3;
    for (std::size_t stride = 0; stride < 3; ++stride) {
      for (std::size_t i = stride; i < baseline.size(); i += 3) {
        p3.push_back(baseline[i]);
      }
    }
    perms.push_back(std::move(p3));
  }

  for (std::size_t i = 0; i < perms.size(); ++i) {
    const auto gotBits = runPool(canonicalizeGroups(perms[i]));
    EXPECT_EQ(gotBits, expectedBits) << "permutation " << i << " differed";
  }
}

} // namespace
