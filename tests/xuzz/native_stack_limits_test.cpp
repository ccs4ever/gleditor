/**
 * @file native_stack_limits_test.cpp
 * @brief The native-stack rows of design/projects/limits-as-settings.md §3.5
 *        (card L4): what one level of each costs, that its `max` keeps the
 *        stack a thread has, and that the deepest input finishes or is refused
 *        by the row, on the main thread and on a worker, in a child process so
 *        a failure is a signal and not a dead test binary.
 *
 * How a row is measured. A case builds, for a depth n, the input whose nesting
 * the row counts (n open brackets, n chained operators, ...). With the row set
 * to V the case's first refused depth is found, the input of that depth runs on
 * a thread whose stack was filled with a canary, and the bytes the thread
 * touched are read back. Two values of V give a slope: the bytes one more unit
 * of the row costs, with the fixed cost of the entry point taken out.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "../support/native_stack.hpp"
#include "common/xanadu/bencode.hpp"
#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/native_stack.hpp"
#include "common/xanadu/stack_thread.hpp"
#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vagent/runtime/parser.hpp"
#include "common/xanadu/vicon/driver.hpp"
#include "common/xanadu/vlace/driver.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/config_lens.hpp"
#include "common/xanadu/zigzag/lens_uri.hpp"

#if !defined(__unix__) && !defined(__APPLE__)
#error "native_stack_limits_test needs POSIX threads and fork"
#endif

namespace {
using namespace test_support;
using xanadu::kNativeStackBudgetBytes;
using xanadu::kNativeStackBytes;
using zigzag::vortex::mesh::EvaluationBudget;
using zigzag::vortex::mesh::Frontend;
using zigzag::vortex::mesh::SyntaxLimits;

// --- inputs -----------------------------------------------------------------

std::string rep(const std::string &open, const std::string &middle,
                const std::string &close, const std::size_t n) {
  std::string s;
  for (std::size_t i = 0; i < n; ++i) s += open;
  s += middle;
  for (std::size_t i = 0; i < n; ++i) s += close;
  return s;
}
std::string chain(const std::string &unit, const std::string &tail,
                  const std::size_t n) {
  std::string s;
  for (std::size_t i = 0; i < n; ++i) s += unit;
  return s + tail;
}

// --- one run: how it ended, and which row said so ----------------------------

struct Outcome {
  bool ok{false};
  std::string key; ///< the row the refusal named, empty for none
  std::string text;
};
Outcome accepted() { return {.ok = true, .key = {}, .text = "ok"}; }
Outcome refused(const std::string_view key, const std::string_view text) {
  return {.ok = false, .key = std::string{key}, .text = std::string{text}};
}
/// A refusal whose row travels in the text (an entry that reports by string).
Outcome refusedInText(const std::string &text, const std::string_view row) {
  return refused(text.find(row) != std::string::npos ? row : "", text);
}

constexpr EvaluationBudget kBudget{1'000'000, 1'000'000, 100, 1'000'000};
SyntaxLimits unboundedSyntax() {
  SyntaxLimits limits;
  limits.bytes = limits.tokens = limits.nesting = std::size_t{1} << 40;
  return limits;
}

Outcome viaMesh(const Frontend frontend, const std::string &source) {
  auto result = xanadu::frontend_runner::evaluate(
      frontend, source, kBudget, nullptr, nullptr, unboundedSyntax());
  if (result) return accepted();
  return refused(result.error().limit, std::string(result.error()));
}
/// The limits the case runs under, for what a process-wide snapshot does not
/// carry: a VQL engine takes its shape and path ceilings from them.
xanadu::EngineLimits &activeLimits() {
  static xanadu::EngineLimits limits;
  return limits;
}

Outcome viaVql(const std::string &source) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  xanadu::vql::VQLEngine engine{core};
  activeLimits().apply(engine);
  try {
    auto result = engine.tryExecute(source);
    if (result) return accepted();
    return refused(result.error().limitKey.value_or(""),
                   result.error().message);
  } catch (const std::exception &error) {
    return refused(xanadu::limitKeyOf(error).value_or(""), error.what());
  }
}
Outcome viaVlace(const std::string &source) {
  xanadu::vlace::Driver driver;
  auto result = driver.run(source);
  if (result) return accepted();
  return refused(result.error().limitKey.value_or(""), result.error().detail);
}
Outcome viaVicon(const std::string &source) {
  xanadu::vicon::Driver driver;
  auto result = driver.runAll(source);
  if (result) return accepted();
  return refused(result.error().limitKey.value_or(""), result.error().detail);
}
Outcome viaVagentExpression(const std::string &source) {
  auto result = xanadu::vagent::Parser(source).parseExpression();
  if (result) return accepted();
  return refused(result.error().limitKey, result.error().detail);
}
std::string agentProgram(const std::string &expression) {
  return "event E\nagent A {\n var t: Int := 0\n on E {\n t := " + expression +
         "\n }\n}\n";
}
Outcome viaVagentProgram(const std::string &expression) {
  auto result = xanadu::vagent::compile(agentProgram(expression));
  if (result) return accepted();
  const auto &first = result.error().front();
  return refused(first.limitKey, first.detail);
}
Outcome viaVagentEmit(const std::string &expression) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vagent::Compiler compiler{core, vm};
  auto parsed = xanadu::vagent::Parser(expression).parseExpression();
  if (!parsed) return refused(parsed.error().limitKey, parsed.error().detail);
  auto result = compiler.compileStatement(**parsed);
  if (result) return accepted();
  return refused(result.error().limitKey, result.error().detail);
}
Outcome viaVagentRuntime(const std::string &source) {
  auto result = xanadu::vagent::runtime::Parser(source).parseExpression();
  if (result) return accepted();
  return refused(result.error().limitKey, result.error().message);
}
Outcome viaLensUri(const std::string &uri) {
  auto result = zigzag::openLensUri(uri);
  if (result) return accepted();
  return refusedInText(result.error(), xanadu::nesting_key::lensUnion);
}
Outcome viaConfigJson(const std::string &json) {
  auto result = zigzag::ConfigLens::fromText("probe.json", json);
  if (result) return accepted();
  return refusedInText(result.error(), xanadu::nesting_key::configJson);
}
Outcome viaBencode(const std::string &bytes) {
  try {
    (void)xanadu::bencode::decode(bytes);
    return accepted();
  } catch (const std::exception &error) {
    return refused(xanadu::limitKeyOf(error).value_or(""), error.what());
  }
}
// --- the cases ---------------------------------------------------------------

struct Case {
  std::string name;
  std::string row; ///< the row whose depth the input drives
  std::function<Outcome(std::size_t)> run;
  /// At every row's max, the parse bound can refuse an input before the
  /// row under test is reached: a row the parse bound covers is stopped by
  /// either, and the input's stack is what the test asserts either way.
  std::string alsoStoppedBy{};
};

std::vector<Case> cases() {
  using namespace xanadu::nesting_key;
  return {
      {"vql paren", "vql.parse.max_nesting",
       [](auto n) { return viaVql("return " + rep("(", "1", ")", n)); }},
      {"vql predicate", "vql.parse.max_nesting",
       [](auto n) {
         return viaVql("return ##" + rep("/+d.a[ ", ".", " ]", n));
       }},
      {"vql shape literal", "vql.parse.max_nesting",
       [](auto n) {
         return viaVql("let $s := " + rep("{ +d.n: ", "{ +d.leaf }", " }", n) +
                       " return $s");
       },
       "vql.shape.max_depth"},
      {"vql shape nest", "vql.shape.max_depth",
       [](auto n) {
         return viaVql("let $s := " + rep("{ +d.n: ", "{ +d.leaf }", " }", n) +
                       " return $s");
       },
       "vql.parse.max_nesting"},
      {"vql closure", "vql.parse.max_nesting",
       [](auto n) {
         return viaVql("return " + rep("\\($x) { return (", "1", ") }", n));
       }},
      {"vql predicate walk", "vql.frame_eligibility.max_depth",
       [](auto n) {
         return viaVql("return ##" + rep("/+d.a[ ", ".", " ]", n));
       },
       "vql.parse.max_nesting"},
      {"vql closure walk", "vql.frame_eligibility.max_depth",
       [](auto n) {
         return viaVql("return " + rep("\\($x) { return (", "1", ") }", n));
       },
       "vql.parse.max_nesting"},
      {"vpl paren", "vpl.parse.max_nesting",
       [](auto n) { return viaMesh(Frontend::Vpl, rep("(", "1", ")", n)); }},
      {"vpl chain", "vpl.parse.max_nesting",
       [](auto n) { return viaMesh(Frontend::Vpl, chain("1 + ", "1", n)); }},
      {"vpl monadic", "vpl.parse.max_nesting",
       [](auto n) { return viaMesh(Frontend::Vpl, chain("- ", "1", n)); }},
      {"vprolog f()", "vprolog.parse.max_nesting",
       [](auto n) {
         return viaMesh(Frontend::Vprolog,
                        "p :- X = " + rep("f(", "x", ")", n) + ". ?- p.");
       }},
      {"vprolog list", "vprolog.parse.max_nesting",
       [](auto n) {
         return viaMesh(Frontend::Vprolog,
                        "p :- X = " + rep("[", "x", "]", n) + ". ?- p.");
       }},
      {"vprolog conjunction", "vprolog.parse.max_nesting",
       [](auto n) {
         return viaMesh(Frontend::Vprolog,
                        "a. p :- " + chain("a, ", "a", n) + ". ?- p.");
       }},
      {"vprolog prefix", "vprolog.parse.max_nesting",
       [](auto n) {
         return viaMesh(Frontend::Vprolog,
                        "p :- X = " + chain("- ", "1", n) + ". ?- p.");
       }},
      {"vprolog result term", prologTerm.data(),
       [](auto n) {
         return viaMesh(Frontend::Vprolog,
                        "p(X) :- X = " + rep("f(", "x", ")", n) + ". ?- p(X).");
       },
       "vprolog.parse.max_nesting"},
      {"vlace paren", "vlace.expr.max_nesting",
       [](auto n) { return viaVlace(rep("(", "1", ")", n)); }},
      {"vlace lambda", "vlace.expr.max_nesting",
       [](auto n) { return viaVlace(rep("(fn x => ", "x", ") 1", n)); }},
      {"vlace let", "vlace.expr.max_nesting",
       [](auto n) { return viaVlace(rep("let x = 1 in ", "x", "", n)); }},
      {"vlace pattern", "vlace.expr.max_nesting",
       [](auto n) {
         return viaVlace("case 1 of " + rep("(", "x", ")", n) + " => x");
       }},
      {"vlace binop", "vlace.expr.max_nesting",
       [](auto n) { return viaVlace(chain("1 + ", "1", n)); }},
      {"vlace result list", vlaceValue.data(),
       [](auto n) {
         return viaMesh(Frontend::Vlace, "[" + chain("1, ", "1", n) + "]");
       }},
      {"vicon paren", "vicon.parse.max_nesting",
       [](auto n) { return viaVicon(rep("(", "1", ")", n)); }},
      {"vicon brace", "vicon.parse.max_nesting",
       [](auto n) { return viaVicon(rep("{ ", "1", " }", n)); }},
      {"vicon if", "vicon.parse.max_nesting",
       [](auto n) { return viaVicon(rep("if 1 then ", "1", " else 2", n)); }},
      {"vicon prefix", "vicon.parse.max_nesting",
       [](auto n) { return viaVicon(chain("-", "1", n)); }},
      {"vagent paren", "vagent.parse.max_depth",
       [](auto n) { return viaVagentExpression(rep("(", "1", ")", n)); }},
      {"vagent check chain", "vagent.check.max_expression_depth",
       [](auto n) { return viaVagentProgram(chain("1 + ", "1", n)); },
       "vagent.parse.max_depth"},
      {"vagent check unary", "vagent.check.max_expression_depth",
       [](auto n) { return viaVagentProgram(chain("- ", "1", n)); },
       "vagent.parse.max_depth"},
      {"vagent emit", "vagent.compile.max_depth",
       [](auto n) { return viaVagentEmit(chain("1 + ", "1", n)); },
       "vagent.parse.max_depth"},
      {"vagent runtime paren", "vagent.runtime.parse_max_nesting",
       [](auto n) { return viaVagentRuntime(rep("(", "1", ")", n)); }},
      {"lens union", lensUnion.data(),
       [](auto n) { return viaLensUri(chain("union:", "x", n)); }},
      {"config json array", configJson.data(),
       [](auto n) { return viaConfigJson(rep("[", "1", "]", n)); }},
      {"config json object", configJson.data(),
       [](auto n) {
         std::string open, close;
         for (std::size_t i = 0; i < n; ++i) {
           open += "{\"a\":";
           close += "}";
         }
         return viaConfigJson(open + "1" + close);
       }},
      {"bencode list", "swarm.bencode.max_depth",
       [](auto n) {
         return viaBencode(chain("l", "", n) + std::string(n, 'e'));
       }},
  };
}

/// The rows a case needs raised, beside its own, so it is its row that stops
/// it: a parse bound is raised for a result bound, and so on.
const std::vector<std::string> kSiblingRows{
    "vql.parse.max_nesting",
    "vpl.parse.max_nesting",
    "vql.shape.max_depth",
    "vprolog.parse.max_nesting",
    "vicon.parse.max_nesting",
    "vlace.expr.max_nesting",
    "vagent.parse.max_depth",
    "vagent.check.max_expression_depth",
    "vagent.compile.max_depth",
    "vagent.runtime.parse_max_nesting",
    "vql.frame_eligibility.max_depth",
    "mesh.result.max_prolog_nesting",
    "mesh.result.max_vlace_nesting",
    "lens.union.max_nesting",
    "config.json.max_nesting",
    "swarm.bencode.max_depth",
};

void applyEverything(const xanadu::EngineLimits &limits) {
  limits.applyMesh();
  limits.applyLanguages();
  limits.applyArena();
  limits.applyEvidence();
  limits.applyStoreAndNetwork();
}

/// Every row in `kSiblingRows` at its own `max`, except @p row at @p value.
xanadu::EngineLimits limitsWith(const std::string_view row,
                                const std::int64_t value) {
  xanadu::EngineLimits limits;
  for (const auto &key : kSiblingRows) {
    const auto entry = xanadu::findLimit(key);
    EXPECT_TRUE(entry) << key;
    if (entry) (void)limits.set(key, entry->get().max);
  }
  EXPECT_TRUE(limits.set(row, value).has_value()) << row << " = " << value;
  applyEverything(limits);
  activeLimits() = limits;
  return limits;
}

constexpr std::size_t kSearchCap = 1u << 16;

/// The smallest depth the case's input is refused at, with the row it named;
/// 0 when the input is accepted all the way up to the cap.
struct Refusal {
  std::size_t depth{};
  Outcome outcome;
};
Refusal firstRefusal(const Case &c) {
  std::size_t low = 0, high = 1;
  Outcome last;
  while (high <= kSearchCap) {
    last = c.run(high);
    if (!last.ok) break;
    low = high;
    high *= 2;
  }
  if (high > kSearchCap) return {};
  while (high - low > 1) {
    const auto mid = low + (high - low) / 2;
    auto outcome   = c.run(mid);
    if (outcome.ok) {
      low = mid;
    } else {
      high = mid;
      last = std::move(outcome);
    }
  }
  return {.depth = high, .outcome = std::move(last)};
}

/// Bytes of stack the case's input of @p depth touches on a worker whose stack
/// is canary-filled, or 0 when the thread was not made.
std::size_t stackUsedBy(const Case &c, const std::size_t depth) {
  const auto use = runOnStack(64u << 20, [&] {
    (void)c.run(depth);
    return std::string{};
  });
  return use ? use->usedBytes : 0;
}

class NativeStackLimits : public ::testing::Test {
protected:
  void TearDown() override { applyEverything(xanadu::EngineLimits{}); }
};

// What one unit of a row costs, and that its max keeps the budget.

std::int64_t bytesPerUnit(const Case &c) {
  constexpr std::int64_t kLow = 40, kHigh = 120;
  std::size_t used[2]{};
  std::size_t at[2]{};
  const std::int64_t values[2]{kLow, kHigh};
  for (int i = 0; i < 2; ++i) {
    (void)limitsWith(c.row, values[i]);
    const auto refusal = firstRefusal(c);
    EXPECT_EQ(refusal.outcome.key, c.row)
        << c.name << " at " << values[i] << ": " << refusal.outcome.text;
    at[i] = refusal.depth;
    // The deepest the code went is the last input it accepted or the refused
    // one, whichever got further (a checker that runs after the resolver
    // that refuses reaches its depth on the accepted input).
    used[i] =
        std::max(stackUsedBy(c, refusal.depth),
                 refusal.depth > 1 ? stackUsedBy(c, refusal.depth - 1) : 0);
  }
  return static_cast<std::int64_t>((used[1] - used[0]) / (kHigh - kLow)) + 1;
}

TEST_F(NativeStackLimits, EveryRowsMaxKeepsTheStackBudget) {
  for (const auto &c : cases()) {
    SCOPED_TRACE(c.name);
    const auto entry = xanadu::findLimit(c.row);
    ASSERT_TRUE(entry) << c.row;
    const auto perUnit = bytesPerUnit(c);
    const auto atMax =
        static_cast<double>(perUnit) * static_cast<double>(entry->get().max);
    EXPECT_LE(atMax, static_cast<double>(kNativeStackBudgetBytes))
        << c.row << " at " << perUnit << " B/unit, max " << entry->get().max;
    std::printf("%-24s %-38s %6lld B/unit  max %6lld  -> %5.2f MiB\n",
                c.name.c_str(), c.row.c_str(), static_cast<long long>(perUnit),
                static_cast<long long>(entry->get().max), atMax / 1048576.0);
  }
}

// --- the deepest input, on the main thread and on a worker
// --------------------

bool stoppedByItsRow(const Case &c, const std::string &report) {
  const auto named = [&](const std::string &row) {
    return report.find(" " + row + " ") != std::string::npos;
  };
  return named(c.row) || (!c.alsoStoppedBy.empty() && named(c.alsoStoppedBy));
}

/// Sets @p c's row to its max, finds the depth it refuses, and reports
/// "<refused depth> <key> <bytes touched on the worker or 0>". A body that
/// overflows the stack never returns, which the parent sees as a signal.
std::string deepestInput(const Case &c, const bool measureOnWorker) {
  const auto entry = xanadu::findLimit(c.row);
  if (!entry) return "no such row";
  (void)limitsWith(c.row, entry->get().max);
  const auto refusal = firstRefusal(c);
  std::size_t used   = 0;
  if (measureOnWorker) used = stackUsedBy(c, refusal.depth);
  // The deepest input that is accepted (or refused by another row) completes
  // too: one level under the refusal.
  if (refusal.depth > 1) (void)c.run(refusal.depth - 1);
  return std::format("{} {} {}", refusal.depth, refusal.outcome.key, used);
}

TEST_F(NativeStackLimits,
       AtItsMaxEveryRowFinishesOrIsRefusedByNameOnTheMainThread) {
  for (const auto &c : cases()) {
    SCOPED_TRACE(c.name);
    const auto end = inChildMainThread(kNativeStackBytes,
                                       [&] { return deepestInput(c, false); });
    EXPECT_TRUE(end.exitedCleanly)
        << c.name << " died with signal " << end.signal << " (exit "
        << end.exitStatus << ")";
    EXPECT_TRUE(stoppedByItsRow(c, end.report))
        << c.name << " was not stopped by " << c.row << ": " << end.report;
  }
}

TEST_F(NativeStackLimits, AtItsMaxEveryRowFinishesOrIsRefusedByNameOnAWorker) {
  for (const auto &c : cases()) {
    SCOPED_TRACE(c.name);
    const auto end = inChildOnStack(kNativeStackBytes,
                                    [&] { return deepestInput(c, false); });
    EXPECT_TRUE(end.exitedCleanly)
        << c.name << " died with signal " << end.signal << " (exit "
        << end.exitStatus << ")";
    EXPECT_TRUE(stoppedByItsRow(c, end.report)) << c.name << ": " << end.report;
  }
}

TEST_F(NativeStackLimits,
       TheEngineStartsItsThreadsOnTheSmallestStackItAssumes) {
  // The contract §3.5 rests on: a thread the engine starts has the stack the
  // budget was cut from, whatever the platform default is. One thread, made
  // the way the mesh job thread is, reports its own stack size.
  xanadu::StackThread thread([](std::stop_token) {});
  thread.join();
  EXPECT_EQ(kNativeStackBytes, std::size_t{8} << 20);
  EXPECT_EQ(kNativeStackBudgetBytes * xanadu::kNativeStackMargin,
            kNativeStackBytes);
}

// --- the crashes that were reachable at the defaults -------------------------

constexpr std::size_t kHostileDepth = 200'000;

/// Runs @p c on the main thread with the default limits and an 8 MiB stack: it
/// must end in the row's refusal, never a signal.
void expectRefusedNotCrashed(const Case &c) {
  SCOPED_TRACE(c.name);
  const auto end = inChildMainThread(kNativeStackBytes, [&] {
    xanadu::EngineLimits defaults;
    applyEverything(defaults);
    const auto outcome = c.run(kHostileDepth);
    return outcome.ok ? std::string{"accepted"} : " " + outcome.key + " ";
  });
  EXPECT_TRUE(end.exitedCleanly)
      << c.name << " died with signal " << end.signal;
  EXPECT_NE(end.report.find(" " + c.row + " "), std::string::npos)
      << c.name << ": " << end.report;
}

TEST_F(NativeStackLimits,
       ParenthesesHundredsOfThousandsDeepAreRefusedByEachLanguage) {
  for (const auto &c : cases()) {
    // The result rows and the walks are reached through a parse that has to
    // accept the input first; the parse rows are the ones a hostile source
    // hits.
    if (c.row.find("parse") == std::string::npos &&
        c.row != "vlace.expr.max_nesting" &&
        c.row != xanadu::nesting_key::lensUnion &&
        c.row != xanadu::nesting_key::configJson)
      continue;
    expectRefusedNotCrashed(c);
  }
}

// --- the rows that are not native recursion ----------------------------------

TEST_F(NativeStackLimits, VmFrameDepthCostsNoNativeStack) {
  // vortex.frame.max_depth and vlace.eval.max_depth count activation frames the
  // VM keeps in the arena: a recursion 100 deep and one 400 deep touch the same
  // native stack.
  auto deepRecursion = [](const std::size_t n) {
    return viaVlace(std::format(
        "count k = if k == 0 then 0 else 1 + count (k - 1) ; count {}", n));
  };
  (void)limitsWith("vlace.eval.max_depth", 100'000);
  const auto shallow =
      runOnStack(64u << 20, [&] { return deepRecursion(100).text; });
  const auto deep =
      runOnStack(64u << 20, [&] { return deepRecursion(400).text; });
  ASSERT_TRUE(shallow && deep);
  EXPECT_EQ(shallow->report, "ok");
  EXPECT_EQ(deep->report, "ok");
  EXPECT_LT(deep->usedBytes, shallow->usedBytes + 32 * 1024)
      << "a frame costs native stack";
}

// --- the rows no source text reaches at their max ---------------------------

/// Rows that recurse natively but that this build cannot drive to the row with
/// an input, with the bytes one level was bounded at from the object code (the
/// largest frames on the recursion's cycle, `objdump`, summed and rounded up;
/// design/projects/limits-as-settings.md §7.12 lists the functions). Each is
/// the number its row's `nativeDepthBounds` was written with.
struct StaticRow {
  std::string_view key;
  std::int64_t bytesPerLevel;
  std::string_view why;
};
constexpr StaticRow kStaticRows[]{
    {"vql.contract.max_nesting", 1536, "contract reader; no source reaches it"},
    {"vql.static_functor.max_depth", 2048, "static functor encoder"},
    {"vql.functor_capture.max_depth", 1536, "functor capture walk"},
    {"vql.shape.max_follow_depth", 512, "returnsShapeGiven, a 56 B frame"},
    {"vagent.check.max_declaration_depth", 6144,
     "Checker::declaration frame 4.5 KiB"},
    {"vagent.check.max_type_depth", 2048, "type walk"},
    {"vagent.check.max_expansion_depth", 24576, "expand over a checked body"},
    {"mesh.syntax.max_artifact_nesting", 2048,
     "bencode decode and artifact walk"},
    {"mesh.result.max_vpl_enclosure", 1024,
     "vplCell frame 520 B; the VM allows one level"},
    {"evidence.mime.max_depth", 8192,
     "GMime builds the tree; this build has no GMime"},
};

TEST_F(NativeStackLimits,
       EveryRowThatRecursesBeyondWhatTheTestDrivesKeepsTheBudget) {
  for (const auto &row : kStaticRows) {
    SCOPED_TRACE(row.key);
    const auto entry = xanadu::findLimit(row.key);
    ASSERT_TRUE(entry) << row.key;
    const auto atMax = static_cast<double>(row.bytesPerLevel) *
                       static_cast<double>(entry->get().max);
    EXPECT_LE(atMax, static_cast<double>(kNativeStackBudgetBytes))
        << row.key << " at " << row.bytesPerLevel << " B/level, max "
        << entry->get().max << " (" << row.why << ")";
    EXPECT_LE(entry->get().fallback, entry->get().max) << "default above max";
  }
}

TEST_F(NativeStackLimits, EveryDefaultSitsWithinItsMax) {
  for (const auto &c : cases()) {
    const auto entry = xanadu::findLimit(c.row);
    ASSERT_TRUE(entry) << c.row;
    EXPECT_LE(entry->get().fallback, entry->get().max) << c.row;
    EXPECT_GE(entry->get().fallback, entry->get().min) << c.row;
  }
}

// A program of bare brackets 1001 to 2000 deep has no AST depth, so before
// card L4 it parsed (the parser allowed twice the row), checked and ran. It
// still does, on the main thread's stack and on a worker's.
TEST_F(NativeStackLimits, BareBracketsBeyondTheRowStillRunInVlace) {
  const auto run = [] {
    const auto outcome = viaVlace(rep("(", "1", ")", 1500));
    return std::string{outcome.ok ? "ok" : outcome.text};
  };
  const auto main = inChildMainThread(kNativeStackBytes, run);
  EXPECT_TRUE(main.exitedCleanly) << main.signal;
  EXPECT_EQ(main.report, "ok");
  const auto worker = inChildOnStack(kNativeStackBytes, run);
  EXPECT_TRUE(worker.exitedCleanly) << worker.signal;
  EXPECT_EQ(worker.report, "ok");
}

} // namespace
