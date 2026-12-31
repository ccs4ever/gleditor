/**
 * @file vortex_stdlib_epistemic_score_test.cpp
 * @brief P19 I4-2 bare-WorkerContext / VortexStdLib TSV vector & domain tests
 * for `std:epistemic` scoring routines.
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
#include <vector>

#if defined(__GLIBC__)
#include <gnu/libc-version.h>
#endif
#include <sys/utsname.h>

#include "../support/vortex_abi_fixture.hpp"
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
using namespace zigzag::vortex;

constexpr double kUnitRoundoff = 0x1p-53;
constexpr double kLibmRelBound = 0x1p-51;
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
  std::map<std::string, std::string> refuse;
};

double parseDoubleExact(const std::string &s) {
  char *end      = nullptr;
  const double v = std::strtod(s.c_str(), &end);
  EXPECT_NE(end, s.c_str()) << "Failed to parse double from: " << s;
  return v;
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
      std::istringstream hs(line);
      std::string tok;
      while (std::getline(hs, tok, '\t')) {
        if (tok.starts_with("cases=")) {
          headerCaseCount = static_cast<std::size_t>(std::stoul(tok.substr(6)));
        }
      }
      continue;
    }
    std::vector<std::string> cols;
    {
      std::istringstream ls(line);
      std::string col;
      while (std::getline(ls, col, '\t')) {
        cols.push_back(std::move(col));
      }
    }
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
      else if (sec == "refuse")
        rec.refuse.emplace(name, val);
    }
    cases.push_back(std::move(rec));
  }
  return cases;
}

std::string hostIdentityLine() {
  std::string libc = "unknown";
#if defined(__GLIBC__)
  libc = gnu_get_libc_version();
#endif
  std::string flags;
  if (std::ifstream cpu("/proc/cpuinfo"); cpu.is_open()) {
    std::string line;
    while (std::getline(cpu, line)) {
      if (line.rfind("flags", 0) == 0) {
        const auto pos = line.find(':');
        if (pos != std::string::npos) {
          std::istringstream fs(line.substr(pos + 1));
          std::string tok;
          std::vector<std::string> found;
          while (fs >> tok) {
            if (tok == "fma" || tok == "fma4" || tok == "avx2" ||
                tok == "avx512f") {
              found.push_back(tok);
            }
          }
          for (std::size_t i = 0; i < found.size(); ++i) {
            if (i > 0) flags += ",";
            flags += found[i];
          }
        }
        break;
      }
    }
  }
  struct utsname u{};
  const std::string machine = (uname(&u) == 0) ? u.machine : "unknown";
  return "libc=" + libc +
         " cpu_dispatch_flags=" + (flags.empty() ? "none" : flags) +
         " machine=" + machine;
}

struct EpistemicHarnessEnv {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};
};

TEST(VortexStdLibEpistemicScoreTest, BootstrapIsOnDemandAndIdempotent) {
  EpistemicHarnessEnv env;

  // The constructor's bootstrap() installs no std:epistemic module.
  EXPECT_FALSE(std::ranges::contains(env.stdlib.modules(),
                                     std::string{"std:epistemic"}));
  EXPECT_FALSE(env.stdlib.hasEpistemic("std:epistemic/beta_mean"));

  const auto slotsBefore = env.arena.cellCount();
  env.stdlib.bootstrapEpistemic();
  const auto slotsAfter = env.arena.cellCount();
  EXPECT_GT(slotsAfter, slotsBefore);

  for (const std::string_view sym :
       {"std:epistemic/finite", "std:epistemic/expm1_series",
        "std:epistemic/beta_mean", "std:epistemic/beta_var",
        "std:epistemic/shrink", "std:epistemic/decay",
        "std:epistemic/clamp_logit", "std:epistemic/sigmoid"}) {
    EXPECT_TRUE(env.stdlib.hasEpistemic(sym)) << "Missing symbol: " << sym;
  }

  // Idempotent second call allocates zero extra cells.
  env.stdlib.bootstrapEpistemic();
  EXPECT_EQ(env.arena.cellCount(), slotsAfter);
}

TEST(VortexStdLibEpistemicScoreTest, I4D1CommittedTsvVectors) {
  std::printf("host: %s\n", hostIdentityLine().c_str());

  std::size_t headerCases = 0;
  const auto cases        = loadVectors(headerCases);
  ASSERT_EQ(headerCases, 704u);
  ASSERT_EQ(cases.size(), 704u);

  EpistemicHarnessEnv env;
  env.stdlib.bootstrapEpistemic();

  std::map<std::string, std::size_t> counts;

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
          << vc.id << " T0 bit mismatch on " << k << " got=" << std::hexfloat
          << got.at(k) << " expected=" << expected;
    }
    for (const auto &[k, refStr] : vc.out) {
      ASSERT_TRUE(got.contains(k)) << vc.id << " missing output " << k;
      const double refd  = parseDoubleExact(refStr);
      const double bound = parseDoubleExact(vc.bound.at(k));
      const double err   = std::abs(got.at(k) - refd);
      double allowed     = bound + kUnitRoundoff * std::abs(refd);
      if (vc.routine.starts_with("libm_")) {
        allowed =
            kLibmRelBound * std::abs(refd) + kUnitRoundoff * std::abs(refd);
      }
      allowed += kDenormalPad;
      EXPECT_LE(err, allowed)
          << vc.id << " output " << k << " err=" << err
          << " allowed=" << allowed
          << (vc.routine.starts_with("libm_") ? " (LIBM > 2 ULP PROBE FAILURE)"
                                              : "");

      const double floor =
          (vc.range.find("subnormal") != std::string::npos) ? 0x1p-1070 : 0.0;
      double cap = std::numeric_limits<double>::infinity();
      if (vc.routine == "beta_mean") {
        cap = 0x1p-51 * std::abs(refd) + floor;
      } else if (vc.routine == "beta_var") {
        cap = 0x1p-49 * std::abs(refd) + floor;
      } else if (vc.routine == "shrink") {
        cap = 0x1p-49 + floor;
      } else if (vc.routine == "decay") {
        cap = 0x1p-49 * std::abs(refd) + floor;
      } else if (vc.routine == "clamp_logit") {
        cap = 8.0 * kUnitRoundoff * (1.0 + std::abs(refd)) + floor;
      } else if (vc.routine == "sigmoid") {
        cap = 0x1p-49 * std::abs(refd) + floor;
      } else if (vc.routine.starts_with("libm_")) {
        cap = 0.0;
      }
      EXPECT_LE(bound, cap) << vc.id << " output " << k << " bound=" << bound
                            << " exceeds I4-D1 §3.1 cap=" << cap;
    }
  };

  test_support::AbiFixture mathAbi;
  for (const auto &vc : cases) {
    if (vc.routine == "libm_exp" || vc.routine == "libm_ln") {
      ++counts[vc.routine];
      const double x = parseDoubleExact(vc.in.at("x"));
      // std:math's exp and ln are VM opcodes, so they run through the module
      // ABI's call, not the host-op bridge that serves native routines.
      const auto res = mathAbi.call(
          "std:math", vc.routine == "libm_exp" ? "exp" : "ln", {x});
      ASSERT_EQ(res.size(), 1u) << vc.id;
      ASSERT_TRUE(std::holds_alternative<double>(res[0])) << vc.id;
      checkOutputs(vc, {{"y", std::get<double>(res[0])}});
      continue;
    }

    if (vc.routine == "beta_mean") {
      ++counts[vc.routine];
      const double a = parseDoubleExact(vc.in.at("alpha"));
      const double b = parseDoubleExact(vc.in.at("beta"));
      const auto res =
          env.stdlib.callEpistemicEx("std:epistemic/beta_mean", {a, b});
      if (!vc.refuse.empty()) {
        EXPECT_FALSE(res.ok) << vc.id;
        EXPECT_EQ(res.status, "refuse_" + vc.refuse.at("name")) << vc.id;
        EXPECT_FALSE(res.scopedRefusal.has_value()) << vc.id;
      } else {
        ASSERT_TRUE(res.ok) << vc.id << " status=" << res.status;
        ASSERT_EQ(res.values.size(), 2u) << vc.id;
        checkOutputs(vc, {{"mu", std::get<double>(res.values[0])},
                          {"one_minus_mu", std::get<double>(res.values[1])}});
      }
      continue;
    }

    if (vc.routine == "beta_var") {
      ++counts[vc.routine];
      const double a = parseDoubleExact(vc.in.at("alpha"));
      const double b = parseDoubleExact(vc.in.at("beta"));
      const auto res =
          env.stdlib.callEpistemicEx("std:epistemic/beta_var", {a, b});
      ASSERT_TRUE(res.ok) << vc.id << " status=" << res.status;
      ASSERT_EQ(res.values.size(), 1u) << vc.id;
      checkOutputs(vc, {{"v", std::get<double>(res.values[0])}});
      continue;
    }

    if (vc.routine == "shrink") {
      ++counts[vc.routine];
      const double a = parseDoubleExact(vc.in.at("alpha"));
      const double b = parseDoubleExact(vc.in.at("beta"));
      const double c = parseDoubleExact(vc.in.at("c"));
      const auto res =
          env.stdlib.callEpistemicEx("std:epistemic/shrink", {a, b, c});
      ASSERT_TRUE(res.ok) << vc.id << " status=" << res.status;
      ASSERT_EQ(res.values.size(), 2u) << vc.id;
      checkOutputs(vc, {{"w", std::get<double>(res.values[0])},
                        {"one_minus_w", std::get<double>(res.values[1])}});
      continue;
    }

    if (vc.routine == "decay") {
      ++counts[vc.routine];
      const double w0  = parseDoubleExact(vc.in.at("w0"));
      const double wc0 = parseDoubleExact(vc.in.at("one_minus_w0"));
      const double age = parseDoubleExact(vc.in.at("age"));
      const double tau = parseDoubleExact(vc.in.at("tau"));
      const auto res   = env.stdlib.callEpistemicEx("std:epistemic/decay",
                                                    {w0, wc0, age, tau});
      ASSERT_TRUE(res.ok) << vc.id << " status=" << res.status;
      ASSERT_EQ(res.values.size(), 2u) << vc.id;
      checkOutputs(vc, {{"w", std::get<double>(res.values[0])},
                        {"one_minus_w", std::get<double>(res.values[1])}});
      continue;
    }

    if (vc.routine == "clamp_logit") {
      ++counts[vc.routine];
      const double w   = parseDoubleExact(vc.in.at("w"));
      const double wc  = parseDoubleExact(vc.in.at("one_minus_w"));
      const double eps = parseDoubleExact(vc.in.at("eps"));
      const auto res =
          env.stdlib.callEpistemicEx("std:epistemic/clamp_logit", {w, wc, eps});
      ASSERT_TRUE(res.ok) << vc.id << " status=" << res.status;
      ASSERT_EQ(res.values.size(), 1u) << vc.id;
      checkOutputs(vc, {{"ell", std::get<double>(res.values[0])}});
      continue;
    }

    if (vc.routine == "sigmoid") {
      ++counts[vc.routine];
      const double s = parseDoubleExact(vc.in.at("s"));
      const auto res = env.stdlib.callEpistemicEx("std:epistemic/sigmoid", {s});
      ASSERT_TRUE(res.ok) << vc.id << " status=" << res.status;
      ASSERT_EQ(res.values.size(), 2u) << vc.id;
      checkOutputs(vc, {{"W", std::get<double>(res.values[0])},
                        {"one_minus_W", std::get<double>(res.values[1])}});
      continue;
    }
  }

  EXPECT_EQ(counts["beta_mean"], 63u);
  EXPECT_EQ(counts["beta_var"], 60u);
  EXPECT_EQ(counts["shrink"], 117u);
  EXPECT_EQ(counts["decay"], 54u);
  EXPECT_EQ(counts["clamp_logit"], 132u);
  EXPECT_EQ(counts["sigmoid"], 56u);
  EXPECT_EQ(counts["libm_exp"], 40u);
  EXPECT_EQ(counts["libm_ln"], 40u);
}

TEST(VortexStdLibEpistemicScoreTest, O9ShrinkAndMetamorphicProperties) {
  EpistemicHarnessEnv env;
  env.stdlib.bootstrapEpistemic();

  // O9: uniform Beta(1,1) yields exact (0.5, 0.5) for all admissible c.
  for (const double c : {0.0, 0.5, 1.0, 1.7, 2.0, 1.0e6}) {
    const auto res =
        env.stdlib.callEpistemic("std:epistemic/shrink", {1.0, 1.0, c});
    ASSERT_EQ(res.size(), 2u);
    EXPECT_DOUBLE_EQ(std::get<double>(res[0]), 0.5);
    EXPECT_DOUBLE_EQ(std::get<double>(res[1]), 0.5);
  }

  // O9: Beta(1,7) has mu=0.125 < 0.5; shrink moves toward 0.5 and never past
  // it.
  const auto low =
      env.stdlib.callEpistemic("std:epistemic/shrink", {1.0, 7.0, 1.0});
  ASSERT_EQ(low.size(), 2u);
  EXPECT_GT(std::get<double>(low[0]), 0.125);
  EXPECT_LT(std::get<double>(low[0]), 0.5);

  // O9: Beta(7,1) has mu=0.875 > 0.5; monotone shrink toward 0.5 in c.
  const auto hi1 =
      env.stdlib.callEpistemic("std:epistemic/shrink", {7.0, 1.0, 1.0});
  const auto hi2 =
      env.stdlib.callEpistemic("std:epistemic/shrink", {7.0, 1.0, 2.0});
  ASSERT_EQ(hi1.size(), 2u);
  ASSERT_EQ(hi2.size(), 2u);
  EXPECT_LT(std::get<double>(hi1[0]), 0.875);
  EXPECT_GT(std::get<double>(hi1[0]), std::get<double>(hi2[0]));
  EXPECT_GE(std::get<double>(hi2[0]), 0.5);

  // Metamorphic: logit(w, 1-w) is odd about 0.5 and 0 at 0.5.
  const auto lHalf =
      env.stdlib.callEpistemic("std:epistemic/clamp_logit", {0.5, 0.5, 1.0e-6});
  ASSERT_EQ(lHalf.size(), 1u);
  EXPECT_DOUBLE_EQ(std::get<double>(lHalf[0]), 0.0);

  const auto lPos =
      env.stdlib.callEpistemic("std:epistemic/clamp_logit", {0.8, 0.2, 1.0e-6});
  const auto lNeg =
      env.stdlib.callEpistemic("std:epistemic/clamp_logit", {0.2, 0.8, 1.0e-6});
  ASSERT_EQ(lPos.size(), 1u);
  ASSERT_EQ(lNeg.size(), 1u);
  EXPECT_NEAR(std::get<double>(lPos[0]) + std::get<double>(lNeg[0]), 0.0,
              1.0e-15);
}

TEST(VortexStdLibEpistemicScoreTest, DomainRefusalsAndCleanPinLifecycle) {
  EpistemicHarnessEnv env;
  env.stdlib.bootstrapEpistemic();

  const double inf = std::numeric_limits<double>::infinity();
  const double nan = std::numeric_limits<double>::quiet_NaN();

  auto expectInvalid = [&](std::string_view path,
                           const std::vector<CellValue> &args) {
    const auto res = env.stdlib.callEpistemicEx(path, args);
    EXPECT_FALSE(res.ok) << path;
    EXPECT_EQ(res.status, "refuse_InvalidEpistemicState") << path;
    EXPECT_FALSE(res.scopedRefusal.has_value()) << path;
    EXPECT_TRUE(zigzag::rankAfter(env.arena, env.core.home(),
                                  env.core.dims().pinningCursors)
                    .empty());
  };

  expectInvalid("std:epistemic/beta_mean", {0.0, 1.0});
  expectInvalid("std:epistemic/beta_mean", {1.0, -1.0});
  expectInvalid("std:epistemic/beta_mean", {inf, 1.0});
  expectInvalid("std:epistemic/beta_mean", {1.0, nan});
  expectInvalid(
      "std:epistemic/beta_mean",
      {std::numeric_limits<double>::max(), std::numeric_limits<double>::max()});

  expectInvalid("std:epistemic/beta_var", {0.0, 1.0});
  expectInvalid("std:epistemic/shrink", {1.0, 1.0, -0.1});
  expectInvalid("std:epistemic/shrink", {1.0, 1.0, 1.0e6 + 1.0});
  expectInvalid("std:epistemic/decay", {-0.01, 1.0, 1.0, 1.0});
  expectInvalid("std:epistemic/decay", {0.5, 1.01, 1.0, 1.0});
  expectInvalid("std:epistemic/decay", {0.5, 0.5, -1.0, 1.0});
  expectInvalid("std:epistemic/decay", {0.5, 0.5, 1.0, 0.0});
  expectInvalid("std:epistemic/clamp_logit", {0.5, 0.5, 1.0e-301});
  expectInvalid("std:epistemic/clamp_logit", {0.5, 0.5, 0.5});
  expectInvalid("std:epistemic/sigmoid", {inf});
  expectInvalid("std:epistemic/sigmoid", {nan});

  // Prior ScopedEvaluationLimits are restored after callEpistemicEx.
  constexpr ScopedEvaluationLimits custom{1234, 5678, 8, 64, 999, 4};
  ASSERT_TRUE(env.vm.setScopedEvaluationLimits(custom));
  const auto okRes =
      env.stdlib.callEpistemicEx("std:epistemic/beta_mean", {8.0, 2.0});
  ASSERT_TRUE(okRes.ok);
  EXPECT_DOUBLE_EQ(std::get<double>(okRes.values[0]), 0.8);
  ASSERT_TRUE(env.vm.scopedEvaluationLimits().has_value());
  EXPECT_EQ(env.vm.scopedEvaluationLimits()->traversalWork, 1234u);
  EXPECT_TRUE(zigzag::rankAfter(env.arena, env.core.home(),
                                env.core.dims().pinningCursors)
                  .empty());
}

bool vectorCaseMatches(const VectorCase &vc,
                       const std::map<std::string, double> &got) {
  if (!vc.refuse.empty()) {
    return false;
  }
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

TEST(VortexStdLibEpistemicScoreTest,
     I4D1MutantsAreKilledByCommittedTsvVectors) {
  constexpr double kLn2 = 0.6931471805599453;

  std::size_t headerCases = 0;
  const auto cases        = loadVectors(headerCases);
  ASSERT_EQ(headerCases, 704u);
  ASSERT_EQ(cases.size(), 704u);

  EpistemicHarnessEnv env;
  env.stdlib.bootstrapEpistemic();

  std::size_t killedVarOld     = 0;
  std::size_t killedLcb        = 0;
  std::size_t killedDecayNaive = 0;
  std::size_t killedLogitDiff  = 0;
  std::size_t killedEpsConst   = 0;

  for (const auto &vc : cases) {
    if (vc.routine == "beta_var") {
      const double a   = parseDoubleExact(vc.in.at("alpha"));
      const double b   = parseDoubleExact(vc.in.at("beta"));
      const double s   = a + b;
      const double den = (s * s) * (s + 1.0);
      const double v   = (den == 0.0) ? 0.0 : (a * b) / den;
      if (!vectorCaseMatches(vc, {{"v", v}})) {
        ++killedVarOld;
      }
      continue;
    }

    if (vc.routine == "shrink") {
      const double a = parseDoubleExact(vc.in.at("alpha"));
      const double b = parseDoubleExact(vc.in.at("beta"));
      const double c = parseDoubleExact(vc.in.at("c"));
      const auto meanRes =
          env.stdlib.callEpistemicEx("std:epistemic/beta_mean", {a, b});
      const auto varRes =
          env.stdlib.callEpistemicEx("std:epistemic/beta_var", {a, b});
      ASSERT_TRUE(meanRes.ok && varRes.ok) << vc.id;
      const double pm  = std::get<double>(meanRes.values[0]);
      const double v   = std::get<double>(varRes.values[0]);
      const double lcb = std::max(0.0, pm - c * std::sqrt(v));
      if (!vectorCaseMatches(vc, {{"w", lcb}, {"one_minus_w", 1.0 - lcb}})) {
        ++killedLcb;
      }
      continue;
    }

    if (vc.routine == "decay") {
      const double w0  = parseDoubleExact(vc.in.at("w0"));
      const double wc0 = parseDoubleExact(vc.in.at("one_minus_w0"));
      const double age = parseDoubleExact(vc.in.at("age"));
      const double tau = parseDoubleExact(vc.in.at("tau"));
      const double hl  = age / tau;
      double w         = 0.5;
      double wc        = 0.5;
      if (!(hl > 1100.0)) {
        const double e = std::exp(-(hl * kLn2));
        w              = 0.5 + e * (w0 - 0.5);
        wc             = 0.5 + e * (wc0 - 0.5);
      }
      if (!vectorCaseMatches(vc, {{"w", w}, {"one_minus_w", wc}})) {
        ++killedDecayNaive;
      }
      continue;
    }

    if (vc.routine == "clamp_logit") {
      const double wIn  = parseDoubleExact(vc.in.at("w"));
      const double wcIn = parseDoubleExact(vc.in.at("one_minus_w"));
      const double eps  = parseDoubleExact(vc.in.at("eps"));

      double p = wIn;
      if (p < eps) {
        p = eps;
      } else if (wcIn < eps) {
        p = 1.0 - eps;
      }
      const double ellDiff = std::log(p / (1.0 - p));
      if (!vectorCaseMatches(vc, {{"ell", ellDiff}})) {
        ++killedLogitDiff;
      }

      const auto epsRes = env.stdlib.callEpistemicEx(
          "std:epistemic/clamp_logit", {wIn, wcIn, 1.0e-6});
      if (!epsRes.ok ||
          !vectorCaseMatches(vc,
                             {{"ell", std::get<double>(epsRes.values[0])}})) {
        ++killedEpsConst;
      }
      continue;
    }
  }

  std::printf("I4-2 mutant kills: var_old=%zu lcb=%zu decay_naive=%zu "
              "logit_diff=%zu eps_const=%zu\n",
              killedVarOld, killedLcb, killedDecayNaive, killedLogitDiff,
              killedEpsConst);

  EXPECT_GT(killedVarOld, 0u);
  EXPECT_GT(killedLcb, 0u);
  EXPECT_GT(killedDecayNaive, 0u);
  EXPECT_GT(killedLogitDiff, 0u);
  EXPECT_GT(killedEpsConst, 0u);
}

} // namespace
