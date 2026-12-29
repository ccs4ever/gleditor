/**
 * @file polyglot_scale_cases.hpp
 * @brief PolyglotScaleTest: large-module stress tests for every frontend.
 *
 * Included at the end of polyglot_module_test.cpp, inside its anonymous
 * namespace, so it shares that file's fixtures (Polyglot, publish*, call,
 * query). It is a header, not a .cpp, so the xuzz_test glob does not compile
 * it a second time.
 *
 * Each case builds a module of N statements (facts, clauses, defs, ...) in a
 * fresh context and records, per size: statements, the cells the install
 * created (arena cell-count delta across the compile and publish, in both the
 * source and the target context), cells per statement, install wall time and
 * the latency of representative calls. Answers are asserted at every size.
 * A table goes to stdout and a CSV to the scratch directory (copied to
 * $GLEDITOR_SCALE_CSV when set). Growth is the log-log slope of cells against
 * statements between successive sizes: above 1.15 a warning, above 1.6 on a
 * stable measurement a failure.
 *
 * Sizes are 10 (the fixed-cost baseline), 100 and 1,000 by default.
 * $GLEDITOR_SCALE_MAX raises the largest size (10000, 50000, 100000);
 * $GLEDITOR_SCALE_SIZES="100,250,400" names the sizes exactly. A case stops
 * climbing once one size took longer than $GLEDITOR_SCALE_STEP_MS (default
 * 1000; 0 means no limit), since the next size is ten times larger.
 * $GLEDITOR_SCALE_DEEP lifts the depth limit of the recursion probe.
 */
#pragma once

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>

#include "../support/scratch_dir.hpp"

namespace scale {

namespace abi = zigzag::vortex::abi;

struct Row {
  std::string frontend;
  std::string shape;
  std::size_t n            = 0; ///< requested size
  std::size_t statements   = 0; ///< facts, clauses, defs, or statements built
  std::size_t sourceBytes  = 0;
  std::int64_t cells       = 0; ///< arena cells created by the install
  double installMs         = 0;
  double invokeMs          = 0; ///< mean over the probes
  std::int64_t invokeCells = 0;
  std::string probes;
  std::string note; ///< "LIMIT: ..." when a size hit one
  std::size_t probeCount = 0;
  bool limit             = false; ///< the size hit a limit or was skipped

  [[nodiscard]] double cellsPerStatement() const {
    return statements == 0 ? 0.0 : double(cells) / double(statements);
  }
};

/// A refusal that names a limit of the runtime: a finding, not a bad case.
inline bool isFinding(const std::string_view what) {
  for (const std::string_view word :
       {"exceeds", "budget", "exhausted", "depth"})
    if (what.find(word) != std::string_view::npos) return true;
  return false;
}

/// The smallest size, run first: its cells are the fixed cost of any install
/// (stdlib images, tables), which the growth fit takes off the others.
constexpr std::size_t kBaseSize = 10;

inline std::vector<std::size_t> sizes() {
  if (const char *list = std::getenv("GLEDITOR_SCALE_SIZES")) {
    // "100,250,400": exactly these, after the base size.
    std::vector<std::size_t> out{kBaseSize};
    std::stringstream in(list);
    for (std::string item; std::getline(in, item, ',');)
      if (const auto v = std::strtoull(item.c_str(), nullptr, 10); v > 0)
        out.push_back(v);
    return out;
  }
  std::size_t max = 1'000;
  if (const char *env = std::getenv("GLEDITOR_SCALE_MAX"))
    if (const auto v = std::strtoull(env, nullptr, 10); v > 0) max = v;
  std::vector<std::size_t> out{kBaseSize};
  for (const std::size_t n : {100UL, 1'000UL, 10'000UL, 50'000UL, 100'000UL})
    if (n <= max) out.push_back(n);
  return out;
}

/// @p fixed, or the sizes $GLEDITOR_SCALE_SIZES names.
inline std::vector<std::size_t> sizesOr(const std::vector<std::size_t> &fixed) {
  return std::getenv("GLEDITOR_SCALE_SIZES") != nullptr ? sizes() : fixed;
}

/// @p big when $GLEDITOR_SCALE_MAX names at least that size, else @p small:
/// a size that takes tens of seconds at -O0 is opt-in.
inline std::size_t bigOr(const std::size_t big, const std::size_t small) {
  if (const char *env = std::getenv("GLEDITOR_SCALE_MAX"))
    if (std::strtoull(env, nullptr, 10) >= big) return big;
  return small;
}

using Clock = std::chrono::steady_clock;

inline double msSince(const Clock::time_point since) {
  return std::chrono::duration<double, std::milli>(Clock::now() - since)
      .count();
}

/// What the call answers, or its fault in @p fault.
inline Answers tryCall(Polyglot &f, const Published &lib,
                       const abi::InstanceHandle instance,
                       const std::string &path, const std::string &name,
                       const std::vector<abi::Value> &args,
                       const abi::BudgetLimit &budget, std::string &fault) {
  auto symbol = f.context->resolve(lib.set, path, abi::ExportKey{name});
  if (!symbol) {
    fault = symbol.error().message;
    return {};
  }
  auto callee = f.context->bind(*symbol, instance);
  std::ignore = f.context->release(*symbol);
  if (!callee) {
    fault = callee.error().message;
    return {};
  }
  auto scope      = f.context->beginScope({});
  const auto done = f.context->invoke(*scope, {.callee       = *callee,
                                               .positional   = args,
                                               .named        = {},
                                               .budget       = budget,
                                               .cancellation = {}});
  Answers out;
  if (const auto *returned = std::get_if<abi::Returned>(&done.outcome)) {
    for (const auto &value : returned->values) out.push_back(f.intOf(value));
  } else if (const auto *yielded = std::get_if<abi::Yielded>(&done.outcome)) {
    while (out.size() < 50) {
      const auto pulled = f.context->pull(yielded->stream, {});
      const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
      if (item == nullptr) {
        if (const auto *failed = std::get_if<abi::Failed>(&pulled.outcome))
          fault = failed->fault.message;
        break;
      }
      out.push_back(f.intOf(item->values.at(0)));
    }
    std::ignore = f.context->close(yielded->stream, abi::CloseMode::Abandon);
  } else if (const auto *failed = std::get_if<abi::Failed>(&done.outcome)) {
    fault = failed->fault.message;
  }
  std::ignore = scope->end(abi::ScopeEnd::Rollback);
  return out;
}

/// Measures the install and the calls of one case in one fixture.
struct Meter {
  Polyglot &f;
  Row &row;

  [[nodiscard]] std::int64_t cells() const {
    return std::int64_t(f.arena.cellCount() + f.source.arena.cellCount());
  }

  template <typename F> decltype(auto) install(F &&body) {
    const auto before = cells();
    const auto start  = Clock::now();
    struct Done {
      Meter &m;
      std::int64_t before;
      Clock::time_point start;
      ~Done() {
        m.row.cells += m.cells() - before;
        m.row.installMs += msSince(start);
      }
    } done{*this, before, start};
    return std::forward<F>(body)();
  }

  template <typename F>
  decltype(auto) invoke(const std::string &label, F &&body) {
    const auto before = cells();
    const auto start  = Clock::now();
    struct Done {
      Meter &m;
      std::int64_t before;
      Clock::time_point start;
      const std::string &label;
      ~Done() {
        const double ms = msSince(start);
        m.row.invokeCells += m.cells() - before;
        m.row.invokeMs = (m.row.invokeMs * double(m.row.probeCount) + ms) /
                         double(m.row.probeCount + 1);
        ++m.row.probeCount;
        char text[96];
        std::snprintf(text, sizeof text, "%s%s=%.2fms",
                      m.row.probes.empty() ? "" : " ", label.c_str(), ms);
        m.row.probes += text;
      }
    } done{*this, before, start, label};
    return std::forward<F>(body)();
  }

  /// Calls export @p name and expects @p want. A fault past 1,000 statements
  /// is a finding noted on the row; at smaller sizes it fails the test.
  void expectCall(const std::string &label, const Published &lib,
                  const abi::InstanceHandle at, const std::string &path,
                  const std::string &name, const std::vector<abi::Value> &args,
                  const Answers &want, const abi::BudgetLimit &budget = {}) {
    std::string fault;
    const auto got = invoke(label, [&] {
      return tryCall(f, lib, at, path, name, args, budget, fault);
    });
    if (!fault.empty()) {
      if (row.n > 1'000) {
        row.note += (row.note.empty() ? "" : "; ") + std::string{"CALL "} +
                    label + ": " + fault;
      } else {
        ADD_FAILURE() << path << " " << name << ": " << fault;
      }
      return;
    }
    EXPECT_EQ(got, want) << label << " at " << row.n;
  }
};

using CaseFn = std::function<void(Meter &, std::size_t n)>;

inline std::string
repeatJoin(std::size_t n, const std::string &sep,
           const std::function<std::string(std::size_t)> &item,
           std::size_t from = 1) {
  std::string out;
  for (std::size_t i = from; i < from + n; ++i) {
    if (i != from) out += sep;
    out += item(i);
  }
  return out;
}

/// Uppercase-letter name for @p i (VPL names carry no digits).
inline std::string letters(std::size_t i) {
  std::string out;
  do {
    out.insert(out.begin(), char('A' + i % 26));
    i /= 26;
  } while (i != 0);
  return "V" + out;
}

/// Base size of a run, to be sure the same answer is not memoised by name.
inline double stepLimitMs() {
  if (const char *env = std::getenv("GLEDITOR_SCALE_STEP_MS"))
    return std::strtod(env, nullptr);
  return 1000;
}

/// Runs @p body at each size of @p which. A @p required run is a promise of
/// the runtime, not a measurement: no size is skipped for taking long, and a
/// limit at any size fails the test.
inline std::vector<Row> run(const std::string &frontend,
                            const std::string &shape, const CaseFn &body,
                            const std::vector<std::size_t> &which = sizes(),
                            const bool required = false) {
  std::vector<Row> rows;
  // Sizes a caller names through $GLEDITOR_SCALE_SIZES are a measurement.
  const bool mustPass = required && std::getenv("GLEDITOR_SCALE_SIZES") == nullptr;
  for (const std::size_t n : which) {
    Row row;
    row.frontend = frontend;
    row.shape    = shape;
    row.n        = n;
    std::fprintf(stderr, "[scale] running %s/%s n=%zu\n", frontend.c_str(),
                 shape.c_str(), n);
    const auto began = Clock::now();
    try {
      Polyglot f;
      Meter meter{f, row};
      body(meter, n);
    } catch (const std::exception &error) {
      row.limit = true;
      row.note  = std::string{"LIMIT: "} + error.what();
      if (row.note.size() > 160) row.note.resize(160);
      if (mustPass)
        ADD_FAILURE() << frontend << "/" << shape << " n=" << n
                      << " must pass: " << error.what();
      // A limit the runtime states ("exceeds") is a finding; anything else at
      // a small size is a broken generator.
      if (n <= 100 && !isFinding(error.what()))
        ADD_FAILURE() << frontend << "/" << shape << " n=" << n << ": "
                      << error.what();
      rows.push_back(row);
      break; // larger sizes would hit the same limit
    }
    rows.push_back(row);
    const double took = msSince(began);
    std::fprintf(stderr, "[scale]   done n=%zu in %.0f ms\n", n, took);
    if (const double cap = stepLimitMs();
<<<<<<< HEAD
        cap > 0 && took > cap && n != kBaseSize && n != which.back()) {
=======
        !mustPass && cap > 0 && took > cap && n != kBaseSize &&
                                          n != which.back()) {
>>>>>>> raise-limits
      Row skipped = row;
      skipped.n =
          which[std::find(which.begin(), which.end(), n) - which.begin() + 1];
      skipped.statements = 0;
      skipped.cells      = 0;
      skipped.limit      = true;
      skipped.note       = "SKIPPED: n=" + std::to_string(n) + " took " +
                     std::to_string(std::lround(took)) +
                     " ms, over GLEDITOR_SCALE_STEP_MS";
      skipped.probes.clear();
      skipped.installMs = skipped.invokeMs = 0;
      rows.push_back(skipped);
      break;
    }
  }
  return rows;
}

/// The fixed cells of any install (images, tables), taken from the two
/// smallest sizes as cells = fixed + perStatement * statements.
inline double fixedCells(const std::vector<Row> &rows) {
  if (rows.size() < 2 || rows[0].limit || rows[1].limit ||
      rows[1].statements <= rows[0].statements)
    return 0;
  const double per = double(rows[1].cells - rows[0].cells) /
                     double(rows[1].statements - rows[0].statements);
  return per <= 0 ? 0
                  : std::max(0.0, double(rows[0].cells) -
                                      per * double(rows[0].statements));
}

/// Log-log slope of @p field between two rows.
inline double logSlope(double a, double b, std::size_t sa, std::size_t sb) {
  if (a <= 0 || b <= 0 || sa == 0 || sb == 0 || sa == sb) return std::nan("");
  return std::log(b / a) / std::log(double(sb) / double(sa));
}

inline void csvAppend(const std::vector<Row> &rows,
                      const std::vector<double> &slopes) {
  const auto timeSlope = [&](std::size_t i, bool install) {
    if (i < 2 || rows[i].limit || rows[i - 1].limit) return std::nan("");
    return install ? logSlope(rows[i - 1].installMs, rows[i].installMs,
                              rows[i - 1].statements, rows[i].statements)
                   : logSlope(rows[i - 1].invokeMs, rows[i].invokeMs,
                              rows[i - 1].statements, rows[i].statements);
  };
  const auto write = [&](const std::filesystem::path &path) {
    const bool fresh = !std::filesystem::exists(path);
    std::ofstream out(path, std::ios::app);
    if (fresh)
      out << "frontend,shape,n,statements,source_bytes,cells,cells_per_stmt,"
             "install_ms,invoke_ms,invoke_cells,slope,install_time_slope,"
             "invoke_time_slope,note\n";
    for (std::size_t i = 0; i < rows.size(); ++i) {
      const Row &r     = rows[i];
      std::string note = r.note;
      std::replace(note.begin(), note.end(), ',', ';');
      out << r.frontend << ',' << r.shape << ',' << r.n << ',' << r.statements
          << ',' << r.sourceBytes << ',' << r.cells << ','
          << r.cellsPerStatement() << ',' << r.installMs << ',' << r.invokeMs
          << ',' << r.invokeCells << ',' << slopes[i] << ','
          << timeSlope(i, true) << ',' << timeSlope(i, false) << ',' << note
          << '\n';
    }
  };
  write(test_support::scratchPath("module_scale.csv"));
  if (const char *copy = std::getenv("GLEDITOR_SCALE_CSV")) write(copy);
}

/// Prints the table, records the CSV and judges growth.
inline void report(const std::vector<Row> &rows) {
  std::vector<double> slopes(rows.size(), std::nan(""));
  const double fixed = fixedCells(rows);
  for (std::size_t i = 2; i < rows.size(); ++i)
    if (!rows[i].limit && !rows[i - 1].limit)
      slopes[i] = logSlope(double(rows[i - 1].cells) - fixed,
                           double(rows[i].cells) - fixed,
                           rows[i - 1].statements, rows[i].statements);
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const Row &r     = rows[i];
    const double its = i >= 2 && !r.limit && !rows[i - 1].limit
                           ? logSlope(rows[i - 1].installMs, r.installMs,
                                      rows[i - 1].statements, r.statements)
                           : std::nan("");
    const double qts = i >= 2 && !r.limit && !rows[i - 1].limit
                           ? logSlope(rows[i - 1].invokeMs, r.invokeMs,
                                      rows[i - 1].statements, r.statements)
                           : std::nan("");
    std::printf(
        "[scale] %-8s %-14s n=%-6zu stmts=%-6zu bytes=%-8zu "
        "cells=%-9lld c/stmt=%-7.2f net/stmt=%-6.2f install=%9.1fms "
        "invoke=%8.2fms "
        "slope=%5.2f tslope=%5.2f qslope=%5.2f  %s %s\n",
        r.frontend.c_str(), r.shape.c_str(), r.n, r.statements, r.sourceBytes,
        static_cast<long long>(r.cells), r.cellsPerStatement(),
        r.statements == 0 ? 0.0
                          : (double(r.cells) - fixed) / double(r.statements),
        r.installMs, r.invokeMs, slopes[i], its, qts, r.note.c_str(),
        r.probes.c_str());
    if (i >= 2 && !std::isnan(slopes[i]) && slopes[i] > 1.15) {
      const bool stable = double(rows[i - 1].cells) - fixed >= 2'000;
      std::printf("[scale] WARNING %s/%s super-linear: slope %.2f between "
                  "%zu and %zu statements\n",
                  r.frontend.c_str(), r.shape.c_str(), slopes[i],
                  rows[i - 1].statements, r.statements);
      if (slopes[i] > 1.6 && stable)
        ADD_FAILURE() << r.frontend << "/" << r.shape
                      << " is quadratic: cells grow with slope " << slopes[i];
    }
  }
  std::fflush(stdout);
  csvAppend(rows, slopes);
}

} // namespace scale

namespace {

using scale::Meter;
using scale::Row;

std::string asText(std::size_t n) { return std::to_string(n); }
abi::Value anInt(std::size_t n) { return abi::Value{std::int64_t(n)}; }

/// Publishes @p program in the source context under @p path as well, where the
/// modules built there find it by the id it has in @p f.
void shareLogic(Polyglot &f, const std::string &program,
                const std::string &path, const abi::ModuleId &expected) {
  std::optional<abi::ModuleBuilder> built;
  {
    xanadu::vprolog::Compiler compiler(f.source.core, f.source.vm);
    xanadu::vprolog::Parser parser(program);
    compiler.compileProgram(parser.parseProgram());
    auto made = compiler.moduleOf(path, "1");
    if (!made) throw std::runtime_error(made.error().message);
    built.emplace(std::move(*made));
  }
  f.source.vm.installWriteGuard();
  EXPECT_EQ(publish(f.source, *built).id, expected);
}

std::string edgeFacts(std::size_t n) {
  std::string out;
  out.reserve(n * 20);
  for (std::size_t i = 1; i <= n; ++i)
    out += "edge(" + asText(i) + ", " + asText(i + 1) + ").\n";
  return out;
}

/// Data and code mixed in one module: N edge facts, N facts of compound terms,
/// nested lists and strings, and three rules over the chain.
std::string mixedFacts(std::size_t n) {
  std::string out = edgeFacts(n);
  out.reserve(out.size() + n * 60);
  for (std::size_t i = 1; i <= n; ++i)
    out += "item(" + asText(i) + ", box(" + asText(i) + ", [" + asText(i) +
           ", [" + asText(i) + ", " + asText(i + 1) + "], f(g(" + asText(i) +
           "))]), \"name_" + asText(i) + "\").\n";
  out += "path(X, X).\n"
         "path(X, Z) :- edge(X, Y), path(Y, Z).\n"
         "near(X, Z) :- edge(X, Y), edge(Y, Z).\n"
         "label(X, S) :- item(X, _, S).\n"
         "final(" +
         asText(n + 1) +
         ").\n"
         "ends(X) :- path(1, X), final(X).\n";
  return out;
}

/// The one answer of `pred(first, _)`, as text, with the call's latency
/// recorded under @p label.
std::string lookup(Meter &m, const Published &lib, abi::InstanceHandle at,
                   const std::string &pred, std::size_t first,
                   const std::string &label, const std::string &path) {
  const std::array<abi::QueryArgument, 2> args{anInt(first), abi::Unbound{}};
  const auto out = m.invoke(label, [&] {
    return m.f.query(lib, at, PredicateKey{pred, 2}, args, path);
  });
  return out.empty() ? std::string{"<none>"} : out.front();
}

void checkLookups(Meter &m, const Published &lib, abi::InstanceHandle at,
                  const std::string &pred, std::size_t n,
                  const std::string &path, std::size_t step) {
  for (const auto &[label, i] :
       std::vector<std::pair<std::string, std::size_t>>{
           {"first", 1}, {"mid", n / 2}, {"last", n}})
    EXPECT_EQ(lookup(m, lib, at, pred, i, label, path), asText(i + step))
        << pred << " " << label << " of " << n;
  const std::array<abi::QueryArgument, 2> miss{anInt(n + 5), abi::Unbound{}};
  EXPECT_TRUE(m.f.query(lib, at, PredicateKey{pred, 2}, miss, path).empty());
  // Every argument bound: one solution, with nothing to report, when the
  // pair holds, and none when it does not.
  for (const auto &[label, i] :
       std::vector<std::pair<std::string, std::size_t>>{
           {"first", 1}, {"mid", n / 2}, {"last", n}}) {
    const std::array<abi::QueryArgument, 2> holds{anInt(i), anInt(i + step)};
    EXPECT_EQ(m.invoke(label + "_bound",
                       [&] {
                         return m.f.query(lib, at, PredicateKey{pred, 2}, holds,
                                          path);
                       }),
              (Texts{"true"}))
        << pred << " bound " << label << " of " << n;
    const std::array<abi::QueryArgument, 2> wrong{anInt(i),
                                                  anInt(i + step + 1)};
    EXPECT_TRUE(m.f.query(lib, at, PredicateKey{pred, 2}, wrong, path).empty())
        << pred << " wrong second argument at " << label << " of " << n;
  }
  const std::array<abi::QueryArgument, 2> none{anInt(n + 5), anInt(n + 6)};
  EXPECT_TRUE(m.f.query(lib, at, PredicateKey{pred, 2}, none, path).empty());
}

TEST(PolyglotScaleTest, VprologFactDatabase) {
  scale::report(
      scale::run("VPROLOG", "edge-facts", [](Meter &m, std::size_t n) {
        const std::string program = edgeFacts(n);
        m.row.statements          = n;
        m.row.sourceBytes         = program.size();
        const auto lib =
            m.install([&] { return m.f.logic(program, "lib:big"); });
        const auto at = m.f.instantiate(lib);
        checkLookups(m, lib, at, "edge", n, "lib:big", 1);
      }));
}

TEST(PolyglotScaleTest, VprologMixedCodeAndData) {
  scale::report(scale::run("VPROLOG", "code+data", [](Meter &m, std::size_t n) {
    const std::string program = mixedFacts(n);
    m.row.statements          = 2 * n + 6;
    m.row.sourceBytes         = program.size();
    const auto lib = m.install([&] { return m.f.logic(program, "lib:big"); });
    const auto at  = m.f.instantiate(lib);
    checkLookups(m, lib, at, "edge", n, "lib:big", 1);
    // Two hops through a rule, at the end of the database.
    EXPECT_EQ(lookup(m, lib, at, "near", n - 2, "near_end", "lib:big"),
              asText(n));
    EXPECT_EQ(lookup(m, lib, at, "near", 1, "near_first", "lib:big"), "3");
    // A string held in a compound fact, found through a rule.
    EXPECT_EQ(lookup(m, lib, at, "label", n / 2, "label_mid", "lib:big"),
              "name_" + asText(n / 2));
    // A recursive rule four steps from the end of the chain.
    const std::array<abi::QueryArgument, 2> tail{anInt(n - 3), abi::Unbound{}};
    const auto reached = m.invoke("path4", [&] {
      return m.f.query(lib, at, PredicateKey{"path", 2}, tail, "lib:big");
    });
    EXPECT_EQ(reached, (Texts{asText(n - 3), asText(n - 2), asText(n - 1),
                              asText(n), asText(n + 1)}));
    // The whole chain: path(1, X) walks n edges deep before final(X) holds.
    // A fault here is a finding, not a failure beyond the default sizes.
    // Its cost grows much faster than its depth (see the findings), so it runs
    // to depth 100, or deeper when $GLEDITOR_SCALE_DEEP is set.
    if (n > 100 && std::getenv("GLEDITOR_SCALE_DEEP") == nullptr) {
      m.row.note = "ends(X) skipped above depth 100";
      return;
    }
    const std::array<abi::QueryArgument, 1> open{abi::Unbound{}};
    const auto deep = m.invoke("ends", [&] {
      return m.f.query(lib, at, PredicateKey{"ends", 1}, open, "lib:big");
    });
    if (deep != Texts{asText(n + 1)}) {
      m.row.note = "ends(X) at depth " + asText(n) + " -> " +
                   (deep.empty() ? std::string{"no answer"} : deep.front());
      if (n <= 100) ADD_FAILURE() << m.row.note;
    }
    // The same goal with its one argument bound, true at the end of the chain
    // and false past it.
    const std::array<abi::QueryArgument, 1> last{anInt(n + 1)};
    EXPECT_EQ(m.f.query(lib, at, PredicateKey{"ends", 1}, last, "lib:big"),
              (Texts{"true"}));
    const std::array<abi::QueryArgument, 1> past{anInt(n + 2)};
    EXPECT_TRUE(
        m.f.query(lib, at, PredicateKey{"ends", 1}, past, "lib:big").empty());
  }));
}

TEST(PolyglotScaleTest, VprologFactsReadAcrossModules) {
  // N facts in one module, read by a VLACE module, a VAgent module and a
  // Vprolog module that each hold no copy: install of the caller is flat, the
  // call goes through the link.
  const auto sizes = scale::sizes();
  std::vector<Row> vlace, agent, prolog;
  for (const std::size_t n : sizes) {
    const auto began = scale::Clock::now();
    Row rv{.frontend = "VLACE", .shape = "xcall-edge", .n = n};
    Row ra{.frontend = "VAGENT", .shape = "xcall-edge", .n = n};
    Row rp{.frontend = "VPROLOG", .shape = "xcall-edge", .n = n};
    try {
      Polyglot f;
      const std::string program = edgeFacts(n);
      const auto big            = f.logic(program, "lib:big");
      shareLogic(f, program, "lib:big", big.id);
      const std::string call = "import \"lib:big\" (edge);\n"
                               "next x = edge x _;\n";
      {
        Meter m{f, rv};
        rv.statements = 1;
        const auto lib =
            m.install([&] { return f.sourceFun(call, "vlace:caller"); });
        const auto at = f.instantiate(lib);
        for (const auto &[label, i] :
             std::vector<std::pair<std::string, std::size_t>>{
                 {"first", 1}, {"mid", n / 2}, {"last", n}})
          m.expectCall(label, lib, at, "vlace:caller", "next", {anInt(i)},
                       Answers{std::int64_t(i + 1)});
      }
      {
        Meter m{f, ra};
        ra.statements  = 1;
        const auto lib = m.install([&] {
          return f.agent("module lib:xagent\n"
                         "import lib:big (edge)\n"
                         "event Boot\n"
                         "agent A {\n"
                         "  def nxt(x: Int): Int { edge(x, _) }\n"
                         "  on Boot { }\n"
                         "}\n");
        });
        const auto at  = f.instantiate(lib);
        for (const auto &[label, i] :
             std::vector<std::pair<std::string, std::size_t>>{
                 {"first", 1}, {"mid", n / 2}, {"last", n}})
          m.expectCall(label, lib, at, "lib:xagent", "nxt", {anInt(i)},
                       Answers{std::int64_t(i + 1)});
      }
      {
        Meter m{f, rp};
        rp.statements  = 2;
        const auto lib = m.install([&] {
          return f.logic(":- import(\"lib:big\", [edge]).\n"
                         "hop(X, Y) :- edge(X, Y).\n"
                         "hop2(X, Z) :- edge(X, Y), edge(Y, Z).\n",
                         "lib:hop");
        });
        const auto at  = f.instantiate(lib);
        for (const auto &[label, i] :
             std::vector<std::pair<std::string, std::size_t>>{
                 {"first", 1}, {"mid", n / 2}, {"last", n}}) {
          const std::array<abi::QueryArgument, 2> args{anInt(i),
                                                       abi::Unbound{}};
          EXPECT_EQ(m.invoke(label,
                             [&] {
                               return f.query(lib, at, PredicateKey{"hop", 2},
                                              args, "lib:hop");
                             }),
                    Texts{asText(i + 1)})
              << "vprolog " << label << " of " << n;
        }
        const std::array<abi::QueryArgument, 2> two{anInt(n - 1),
                                                    abi::Unbound{}};
        EXPECT_EQ(f.query(lib, at, PredicateKey{"hop2", 2}, two, "lib:hop"),
                  Texts{asText(n + 1)});
      }
    } catch (const std::exception &error) {
      for (Row *r : {&rv, &ra, &rp})
        if (r->note.empty()) r->note = std::string{"LIMIT: "} + error.what();
      if (n <= 100) ADD_FAILURE() << "n=" << n << ": " << error.what();
      vlace.push_back(rv);
      agent.push_back(ra);
      prolog.push_back(rp);
      break;
    }
    vlace.push_back(rv);
    agent.push_back(ra);
    prolog.push_back(rp);
    const double took = scale::msSince(began);
    std::fprintf(stderr, "[scale]   done xcall n=%zu in %.0f ms\n", n, took);
    if (const double cap = scale::stepLimitMs(); cap > 0 && took > cap) break;
  }
  // The caller's own size does not change, so growth here is not judged by
  // slope: print only.
  for (const auto *rows : {&vlace, &agent, &prolog})
    for (const Row &r : *rows)
      std::printf("[scale] %-8s %-14s n=%-6zu cells=%-6lld install=%8.1fms "
                  "invoke=%8.2fms %s %s\n",
                  r.frontend.c_str(), r.shape.c_str(), r.n,
                  static_cast<long long>(r.cells), r.installMs, r.invokeMs,
                  r.note.c_str(), r.probes.c_str());
  std::fflush(stdout);
  std::vector<double> none(vlace.size(), std::nan(""));
  scale::csvAppend(vlace, none);
  scale::csvAppend(agent, none);
  scale::csvAppend(prolog, none);
}

TEST(PolyglotScaleTest, VagentManyDefs) {
  scale::report(scale::run("VAGENT", "defs", [](Meter &m, std::size_t n) {
    std::string src = "module lib:big\nevent Boot\nagent A {\n";
    for (std::size_t i = 1; i <= n; ++i)
      src +=
          "  def f" + asText(i) + "(x: Int): Int { x + " + asText(i) + " }\n";
    src += "  on Boot { }\n}\n";
    m.row.statements  = n;
    m.row.sourceBytes = src.size();
    const auto lib    = m.install([&] { return m.f.agent(src); });
    const auto at     = m.f.instantiate(lib);
    for (const std::size_t i : {std::size_t{1}, n / 2, n})
<<<<<<< HEAD
      m.expectCall("f" + asText(i), lib, at, "lib:big", "f" + asText(i),
                   {anInt(7)}, Answers{std::int64_t(7 + i)});
  }));
=======
      m.expectCall("f" + asText(i), lib, at, "lib:big", "f" + asText(i), {anInt(7)}, Answers{std::int64_t(7 + i)});
  }, scale::sizesOr({scale::kBaseSize, 1'000}), true));
>>>>>>> raise-limits
}

TEST(PolyglotScaleTest, VagentLongBody) {
  // N statements in one def: a chain of lets, each reading the one before.
  scale::report(
      scale::run("VAGENT", "stmts-in-def", [](Meter &m, std::size_t n) {
        std::string src = "module lib:big\nevent Boot\nagent A {\n"
                          "  def run(x: Int): Int {\n    let a0 := x\n";
        for (std::size_t i = 1; i <= n; ++i)
          src += "    let a" + asText(i) + " := a" + asText(i - 1) + " + 1\n";
        src += "    a" + asText(n) + "\n  }\n  on Boot { }\n}\n";
        m.row.statements  = n;
        m.row.sourceBytes = src.size();
        const auto lib    = m.install([&] { return m.f.agent(src); });
        const auto at     = m.f.instantiate(lib);
        m.expectCall("run", lib, at, "lib:big", "run", {anInt(0)},
                     Answers{std::int64_t(n)}, {.cycles = 100'000'000});
      }));
}

TEST(PolyglotScaleTest, VagentWideMatch) {
  scale::report(scale::run("VAGENT", "match-arms", [](Meter &m, std::size_t n) {
    std::string src = "module lib:big\nevent Boot\nagent A {\n"
                      "  def pick(x: Int): Int {\n    match x with {\n";
    for (std::size_t i = 1; i <= n; ++i)
      src += "      " + asText(i) + " => " + asText(i + 1000) + "\n";
    src += "      _ => 0\n    }\n  }\n  on Boot { }\n}\n";
    m.row.statements  = n + 1;
    m.row.sourceBytes = src.size();
    const auto lib    = m.install([&] { return m.f.agent(src); });
    const auto at     = m.f.instantiate(lib);
    for (const std::size_t i : {std::size_t{1}, n / 2, n, n + 1})
      m.expectCall("pick" + asText(i), lib, at, "lib:big", "pick", {anInt(i)},
                   Answers{i == n + 1 ? 0 : std::int64_t(i + 1000)});
  }));
}

TEST(PolyglotScaleTest, VagentBigListLiteral) {
  scale::report(
      scale::run("VAGENT", "list-literal", [](Meter &m, std::size_t n) {
        const std::string src =
            "module lib:big\nevent Boot\nagent A {\n"
            "  def nth(i: Int): Int {\n    let xs := [" +
            scale::repeatJoin(n, ", ",
                              [](std::size_t i) { return asText(i * 3); }) +
            "]\n    xs[i]\n  }\n  on Boot { }\n}\n";
        m.row.statements  = n;
        m.row.sourceBytes = src.size();
        const auto lib    = m.install([&] { return m.f.agent(src); });
        const auto at     = m.f.instantiate(lib);
        for (const std::size_t i : {std::size_t{1}, n / 2, n})
          m.expectCall("nth" + asText(i), lib, at, "lib:big", "nth", {anInt(i)},
                       Answers{std::int64_t(i * 3)}, {.cycles = 100'000'000});
      }));
}

TEST(PolyglotScaleTest, VagentBigMapLiteral) {
  scale::report(
      scale::run("VAGENT", "map-literal", [](Meter &m, std::size_t n) {
        const std::string entries =
            scale::repeatJoin(n, ", ", [](std::size_t i) {
              return "\"k" + asText(i) + "\": " + asText(i * 2);
            });
        const auto key = [](std::size_t i) {
          return "tbl[\"k" + asText(i) + "\"]";
        };
        const std::string src = "module lib:big\nevent Boot\nagent A {\n"
                                "  def ends(): Int {\n    let tbl := Map { " +
                                entries + " }\n    " + key(1) + " + " +
                                key(n / 2) + " + " + key(n) +
                                "\n  }\n  on Boot { }\n}\n";
        m.row.statements  = n;
        m.row.sourceBytes = src.size();
        const auto lib    = m.install([&] { return m.f.agent(src); });
        const auto at     = m.f.instantiate(lib);
        m.expectCall("first+mid+last", lib, at, "lib:big", "ends", {},
                     Answers{std::int64_t(2 * (1 + n / 2 + n))},
                     {.cycles = 100'000'000});
      }));
}

TEST(PolyglotScaleTest, VagentManyAgents) {
  scale::report(scale::run("VAGENT", "agents", [](Meter &m, std::size_t n) {
    const std::size_t agents = std::max<std::size_t>(1, n / 5);
    std::string src          = "module lib:big\nevent Boot\n";
    for (std::size_t i = 1; i <= agents; ++i) {
      src += "agent A" + asText(i) + " {\n";
      for (std::size_t j = 1; j <= 4; ++j)
        src += "  def d" + asText(i) + "_" + asText(j) +
               "(x: Int): Int { x + " + asText(i + j) + " }\n";
      src += "  on Boot { }\n}\n";
    }
    m.row.statements  = agents * 5;
    m.row.sourceBytes = src.size();
    const auto lib    = m.install([&] { return m.f.agent(src); });
    // How many of the agents' defs the module exports.
    std::size_t resolved = 0;
    for (std::size_t j = 1; j <= agents; ++j)
      if (auto sym = m.f.context->resolve(
              lib.set, "lib:big", abi::ExportKey{"d" + asText(j) + "_1"})) {
        ++resolved;
        std::ignore = m.f.context->release(*sym);
      }
    m.row.note = "exports " + asText(resolved) + "/" + asText(agents);
    EXPECT_EQ(resolved, agents);
    // Every agent's defs run, not only the last agent's.
    const auto at = m.f.instantiate(lib);
    for (const std::size_t i : {std::size_t{1}, (agents + 1) / 2, agents})
      m.expectCall("d" + asText(i), lib, at, "lib:big", "d" + asText(i) + "_1",
                   {anInt(7)}, Answers{std::int64_t(7 + i + 1)});
  }));
}

TEST(PolyglotScaleTest, VlaceManyFunctions) {
  scale::report(scale::run("VLACE", "functions", [](Meter &m, std::size_t n) {
    std::string src;
    for (std::size_t i = 1; i <= n; ++i)
      src += "f" + asText(i) + " x = x + " + asText(i) + ";\n";
    m.row.statements  = n;
    m.row.sourceBytes = src.size();
    const auto lib    = m.install([&] { return m.f.fun(src, "vlace:big"); });
    const auto at     = m.f.instantiate(lib);
    for (const std::size_t i : {std::size_t{1}, n / 2, n})
<<<<<<< HEAD
      m.expectCall("f" + asText(i), lib, at, "vlace:big", "f" + asText(i),
                   {anInt(7)}, Answers{std::int64_t(7 + i)});
  }));
=======
      m.expectCall("f" + asText(i), lib, at, "vlace:big", "f" + asText(i), {anInt(7)}, Answers{std::int64_t(7 + i)});
  }, scale::sizesOr({scale::kBaseSize, scale::bigOr(1'000, 320)}), true));
>>>>>>> raise-limits
}

TEST(PolyglotScaleTest, VlaceLongListLiteral) {
  scale::report(
      scale::run("VLACE", "list-literal", [](Meter &m, std::size_t n) {
        const std::string src =
            "[" +
            scale::repeatJoin(n, ", ",
                              [](std::size_t i) { return asText(i); }) +
            "]";
        m.row.statements  = n;
        m.row.sourceBytes = src.size();
        const auto shown  = m.install([&] { return m.f.vlace(src); });
        if (shown.rfind("ERR:", 0) == 0 && n > 1'000) {
          m.row.limit = true;
          m.row.note  = "LIMIT: " + shown.substr(0, 120);
          return;
        }
        EXPECT_EQ(shown.substr(0, 8), "[1, 2, 3") << shown.substr(0, 60);
        if (shown.ends_with(", ...]")) {
          m.row.note = "render elides the tail";
        } else {
          EXPECT_EQ(shown.substr(shown.size() - (asText(n).size() + 1)),
                    asText(n) + "]");
        }
      }));
}

TEST(PolyglotScaleTest, VplLongProgram) {
  scale::report(scale::run("VPL", "statements", [](Meter &m, std::size_t n) {
    std::string src;
    for (std::size_t i = 1; i <= n; ++i)
      src += scale::letters(i) + " ← " + asText(i) + "\n";
    src += scale::letters(n) + " + " + scale::letters(1);
    m.row.statements  = n + 1;
    m.row.sourceBytes = src.size();
    m.install([&] { return publishView(m.f, src, "vpl:big"); });
    EXPECT_EQ(
        m.invoke("main",
                 [&] { return m.f.vpl("import 'vpl:big' (main)\nmain"); }),
        Answers{std::int64_t(n + 1)});
  }));
}

TEST(PolyglotScaleTest, VqlManyDefsAndLongExpression) {
  scale::report(scale::run("VQL", "defs", [](Meter &m, std::size_t n) {
    std::string src;
    std::vector<std::string> names;
    for (std::size_t i = 1; i <= n; ++i) names.push_back("d" + asText(i));
    const std::vector<std::string> probes{"d1", "d" + asText(n / 2),
                                          "d" + asText(n)};
    for (std::size_t i = 1; i <= n; ++i)
      src += "def pure d" + asText(i) + "($a: Int): Int := $a + " + asText(i) +
             "; ";
    src += "##";
    m.row.statements  = n;
    m.row.sourceBytes = src.size();
    const auto lib =
        m.install([&] { return publishVql(m.f, src, "vql:big", names); });
    const auto at = m.f.instantiate(lib);
    for (const auto &name : probes) {
      const std::size_t i = std::stoull(name.substr(1));
      m.expectCall(name, lib, at, "vql:big", name, {anInt(7)},
                   Answers{std::int64_t(7 + i)});
    }
 }, scale::sizesOr({scale::kBaseSize, 100, scale::bigOr(1'000, 100)}), true));
  scale::report(scale::run("VQL", "n-term-expr", [](Meter &m, std::size_t n) {
    std::string src = "def pure total($a: Int): Int := $a";
    for (std::size_t i = 1; i <= n; ++i) src += " + 1";
    src += "; ##";
    m.row.statements  = n;
    m.row.sourceBytes = src.size();
    const auto lib =
        m.install([&] { return publishVql(m.f, src, "vql:expr", {"total"}); });
    const auto at = m.f.instantiate(lib);
<<<<<<< HEAD
    m.expectCall("total", lib, at, "vql:expr", "total", {anInt(0)},
                 Answers{std::int64_t(n)});
  }));
=======
    m.expectCall("total", lib, at, "vql:expr", "total", {anInt(0)}, Answers{std::int64_t(n)});
  }, scale::sizesOr({scale::kBaseSize, 60, 256}), true));
>>>>>>> raise-limits
}

TEST(PolyglotScaleTest, ViconManyProcedures) {
  scale::report(scale::run("VICON", "procedures", [](Meter &m, std::size_t n) {
    std::string src;
    for (std::size_t i = 1; i <= n; ++i)
      src += "procedure p" + asText(i) + "(n) n + " + asText(i) + " end\n";
    src += "p1(0)";
    m.row.statements  = n;
    m.row.sourceBytes = src.size();
    const auto lib =
        m.install([&] { return publishIcon(m.f, src, "icon:big"); });
    const auto at = m.f.instantiate(lib);
    for (const std::size_t i : {std::size_t{1}, n / 2, n})
      m.expectCall("p" + asText(i), lib, at, "icon:big", "p" + asText(i),
                   {anInt(7)}, Answers{std::int64_t(7 + i)});
  }));
}

TEST(PolyglotScaleTest, ModuleGraphOfLinkedModules) {
  // K modules of M statements each, every one calling the one before it
  // through a link. All VLACE here; the mixed chains follow.
  constexpr std::size_t kModules = 8;
  scale::report(scale::run("MIXED", "chain-8", [](Meter &m, std::size_t n) {
    const std::size_t per = std::max<std::size_t>(2, n / kModules);
    m.row.statements      = per * kModules;
    for (std::size_t k = 1; k <= kModules; ++k) {
      const std::string path = "scale:m" + asText(k);
      const std::string prev = "scale:m" + asText(k - 1);
      {
        std::string src;
        if (k > 1)
          src += "import \"" + prev + "\" (top" + asText(k - 1) + ");\n";
        for (std::size_t j = 1; j < per; ++j)
          src += "g" + asText(k) + "_" + asText(j) + " x = x + " + asText(j) +
                 ";\n";
        src +=
            "top" + asText(k) + " x = " +
            (k > 1 ? "top" + asText(k - 1) + " x + 1" : std::string{"x + 1"}) +
            ";\n";
        m.row.sourceBytes += src.size();
        m.install([&] { return m.f.fun(src, path); });
      }
    }
    const auto set = m.f.context->moduleSet();
    ASSERT_TRUE(set) << set.error().message;
    const auto id = m.f.context->lookup(*set, "scale:m" + asText(kModules));
    ASSERT_TRUE(id);
    Published top{*id, *set};
    const auto at = m.f.instantiate(top);
    m.expectCall("top", top, at, "scale:m" + asText(kModules),
                 "top" + asText(kModules), {anInt(0)},
                 Answers{std::int64_t(kModules)});
  }));
}

<<<<<<< HEAD
/// What a query cost: the answers (as @ref Polyglot::query renders them), and
/// the VM cycles and cells each pull spent, the last pull being the one that
/// ends the stream.
struct QueryCost {
  Texts answers;
  std::vector<std::uint64_t> cycles;
  std::vector<std::uint32_t> cells;
};

QueryCost costOf(Polyglot &f, const Published &lib, abi::InstanceHandle at,
                 const PredicateKey &key,
                 std::span<const abi::QueryArgument> args,
                 const std::string &path) {
  QueryCost cost;
  auto predicate = f.context->resolve(lib.set, path, key);
  EXPECT_TRUE(predicate);
  if (!predicate) return cost;
  auto scope  = f.context->beginScope({});
  auto stream = f.context->query(*scope, {.predicate    = *predicate,
                                          .instance     = at,
                                          .arguments    = args,
                                          .budget       = {},
                                          .cancellation = {}});
  std::ignore = f.context->release(*predicate);
  EXPECT_TRUE(stream);
  if (!stream) return cost;
  for (;;) {
    const auto pulled = f.context->pull(*stream, {});
    cost.cycles.push_back(pulled.usage.cycles);
    cost.cells.push_back(pulled.usage.cells);
    const auto *item = std::get_if<abi::Item>(&pulled.outcome);
    if (item == nullptr) {
      EXPECT_TRUE(std::holds_alternative<abi::End>(pulled.outcome));
      break;
    }
    if (item->values.empty()) {
      cost.answers.push_back("true");
      continue;
    }
    const auto *ref = std::get_if<abi::Reference>(&item->values.back().view());
    auto text       = ref ? f.context->renderTerm(ref->target)
                          : std::expected<std::string, abi::Fault>{"?"};
    cost.answers.push_back(text ? *text : std::string{"?"});
  }
  EXPECT_TRUE(f.context->close(*stream, abi::CloseMode::Abandon));
  EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
  return cost;
}

TEST(PolyglotScaleTest, VprologIndexKeepsClauseOrderAndSemantics) {
  // 20 numbered facts, then clauses that put the same and other keys behind
  // them: a duplicate key, atoms, compounds of two arities, a clause with a
  // variable first argument, one with a body, and a late fact. Every query
  // must answer what a scan of all clauses in order does.
  std::string program;
  for (int i = 1; i <= 20; ++i)
    program += "kind(" + std::to_string(i) + ", v_" + std::to_string(i) + ").\n";
  program += "kind(a, atom_a).\n"
             "kind(f(x), fx).\n"
             "kind(f(x, y), fxy).\n"
             "kind(3, three_again).\n"
             "kind(_, wild).\n"
             "kind(7, seven_late).\n"
             "kind(N, big) :- integer(N), N > 18.\n"
             "kind(\"s\", str).\n"
             "kind([1, 2], list).\n"
             // Goals whose first argument is known when the caller compiles,
             // and goals whose first argument a unification binds first.
             "pa(V) :- kind(a, V).\n"
             "pfx(V) :- kind(f(x), V).\n"
             "pfxy(V) :- kind(f(x, y), V).\n"
             "pfz(V) :- kind(f(z), V).\n"
             "pl(V) :- kind([1, 2], V).\n"
             "ps(V) :- kind(\"s\", V).\n"
             "pfloat(V) :- kind(1.0, V).\n"
             "ptrue(V) :- kind(true, V).\n"
             "pbound(K, V) :- K = f(x), kind(K, V).\n"
             "pjoin(K, V) :- kind(K, V), K = 3.\n"
             "pcut(V) :- kind(3, V), !.\n"
             "pnone(V) :- kind(zzz, V).\n";
  Polyglot f;
  const auto lib = f.logic(program, "lib:kinds");
  const auto at  = f.instantiate(lib);
  const auto one = [&](std::int64_t k) {
    const std::array<abi::QueryArgument, 2> args{abi::Value{k}, abi::Unbound{}};
    return f.query(lib, at, PredicateKey{"kind", 2}, args, "lib:kinds");
  };
  const auto goal = [&](const char *name) {
    const std::array<abi::QueryArgument, 1> args{abi::Unbound{}};
    return f.query(lib, at, PredicateKey{name, 1}, args, "lib:kinds");
  };
  EXPECT_EQ(one(1), (Texts{"v_1", "wild"}));
  EXPECT_EQ(one(3), (Texts{"v_3", "three_again", "wild"}));
  EXPECT_EQ(one(7), (Texts{"v_7", "wild", "seven_late"}));
  EXPECT_EQ(one(19), (Texts{"v_19", "wild", "big"}));
  EXPECT_EQ(one(20), (Texts{"v_20", "wild", "big"}));
  EXPECT_EQ(one(21), (Texts{"wild", "big"}));
  EXPECT_EQ(one(-4), (Texts{"wild"}));
  EXPECT_EQ(goal("pa"), (Texts{"atom_a", "wild"}));
  EXPECT_EQ(goal("pfx"), (Texts{"fx", "wild"}));
  EXPECT_EQ(goal("pfxy"), (Texts{"fxy", "wild"}));
  EXPECT_EQ(goal("pfz"), (Texts{"wild"}));
  EXPECT_EQ(goal("pl"), (Texts{"wild", "list"}));
  EXPECT_EQ(goal("ps"), (Texts{"wild", "str"}));
  EXPECT_EQ(goal("pfloat"), (Texts{"wild"}));
  EXPECT_EQ(goal("ptrue"), (Texts{"wild"}));
  EXPECT_EQ(goal("pcut"), (Texts{"v_3"}));
  EXPECT_EQ(goal("pnone"), (Texts{"wild"}));
  // The first argument bound by an earlier goal, then by the caller's own.
  const std::array<abi::QueryArgument, 2> open{abi::Unbound{}, abi::Unbound{}};
  EXPECT_EQ(f.query(lib, at, PredicateKey{"pbound", 2}, open, "lib:kinds"),
            (Texts{"fx", "wild"}));
  const std::array<abi::QueryArgument, 2> joinOne{abi::Unbound{},
                                                  abi::Unbound{}};
  // pjoin(K, V): kind(K, V) with K open walks every clause; only the ones that
  // leave K to unify with 3 survive, in clause order.
  EXPECT_EQ(f.query(lib, at, PredicateKey{"pjoin", 2}, joinOne, "lib:kinds"),
            (Texts{"v_3", "three_again", "wild"}));
  // The first argument open: all clauses in order, so the first 20 answers are
  // the numbered facts'.
  Texts expected;
  for (int i = 1; i <= 20; ++i) expected.push_back("v_" + std::to_string(i));
  EXPECT_EQ(f.query(lib, at, PredicateKey{"kind", 2}, open, "lib:kinds"),
            expected);
  // Every argument bound: one solution when the pair is a clause's, none
  // otherwise.
  const std::array<abi::QueryArgument, 2> both{
      abi::Value{std::int64_t{3}}, abi::Value{abi::TextRef{"three_again"}}};
  EXPECT_EQ(f.query(lib, at, PredicateKey{"kind", 2}, both, "lib:kinds"),
            (Texts{"true"}));
  const std::array<abi::QueryArgument, 2> viaWild{
      abi::Value{std::int64_t{3}}, abi::Value{abi::TextRef{"wild"}}};
  EXPECT_EQ(f.query(lib, at, PredicateKey{"kind", 2}, viaWild, "lib:kinds"),
            (Texts{"true"}));
  const std::array<abi::QueryArgument, 2> neither{
      abi::Value{std::int64_t{3}}, abi::Value{abi::TextRef{"nope"}}};
  EXPECT_TRUE(
      f.query(lib, at, PredicateKey{"kind", 2}, neither, "lib:kinds").empty());
}

TEST(PolyglotScaleTest, VprologIndexLookupCostDoesNotGrowWithFactCount) {
  // The cycles and cells one lookup spends are the same at 200 and at 2,000
  // facts, whichever key it asks, and a key with one fact leaves nothing to
  // retry: the pull after the answer ends the stream at once.
  struct Measure {
    QueryCost first, middle, last, bound, miss;
  };
  const auto measure = [](std::size_t n) {
    Polyglot f;
    const auto lib = f.logic(edgeFacts(n), "lib:big");
    const auto at  = f.instantiate(lib);
    const auto cost = [&](std::size_t key) {
      const std::array<abi::QueryArgument, 2> args{anInt(key), abi::Unbound{}};
      return costOf(f, lib, at, PredicateKey{"edge", 2}, args, "lib:big");
    };
    // The first query of an instance builds the index: not what is measured.
    EXPECT_EQ(cost(1).answers, (Texts{"2"}));
    Measure m;
    m.first  = cost(1);
    m.middle = cost(n / 2);
    m.last   = cost(n);
    const std::array<abi::QueryArgument, 2> both{anInt(n / 2),
                                                 anInt(n / 2 + 1)};
    m.bound = costOf(f, lib, at, PredicateKey{"edge", 2}, both, "lib:big");
    m.miss  = cost(n + 7);
    return m;
  };
  const Measure small = measure(200);
  const Measure large = measure(2000);
  EXPECT_EQ(large.first.answers, (Texts{"2"}));
  EXPECT_EQ(large.middle.answers, (Texts{"1001"}));
  EXPECT_EQ(large.last.answers, (Texts{"2001"}));
  EXPECT_EQ(large.bound.answers, (Texts{"true"}));
  EXPECT_TRUE(large.miss.answers.empty());
  const auto total = [](const std::vector<std::uint64_t> &v) {
    std::uint64_t sum = 0;
    for (const auto c : v) sum += c;
    return sum;
  };
  for (const auto &[label, a, b] :
       {std::tuple<const char *, const QueryCost &, const QueryCost &>{
            "first", small.first, large.first},
        {"middle", small.middle, large.middle},
        {"last", small.last, large.last},
        {"bound", small.bound, large.bound},
        {"miss", small.miss, large.miss}}) {
    std::fprintf(stderr, "[index] %-6s cycles %llu -> %llu, cells %u -> %u\n",
                 label, static_cast<unsigned long long>(total(a.cycles)),
                 static_cast<unsigned long long>(total(b.cycles)),
                 a.cells.empty() ? 0U : a.cells.front(),
                 b.cells.empty() ? 0U : b.cells.front());
    // Ten times the facts, at most a few more cycles (the key hashes to the
    // same run); a scan would spend ten times as many.
    EXPECT_LE(total(b.cycles), total(a.cycles) + total(a.cycles) / 2 + 20)
        << label;
    EXPECT_LE(b.cells.empty() ? 0U : b.cells.front(),
              (a.cells.empty() ? 0U : a.cells.front()) + 16)
        << label;
  }
  // One answer, then the end: the pull after the answer retries nothing.
  ASSERT_EQ(large.middle.cycles.size(), 2U);
  // (A leftover choice point costs the retry about five cycles more.)
  EXPECT_LE(large.middle.cycles.back(), 2U);
}

TEST(PolyglotScaleTest, VlaceCallsVprologPredicateOfThousandsOfFacts) {
  // Before the index this call spent the cycle budget scanning 5,000 facts and
  // failed with "Exceeded max cycles".
  for (const std::size_t facts : {std::size_t{5000}, std::size_t{10000}}) {
    Polyglot f;
    const std::string program = edgeFacts(facts);
    const auto big            = f.logic(program, "lib:big");
    shareLogic(f, program, "lib:big", big.id);
    const auto lib = f.sourceFun("import \"lib:big\" (edge);\n"
                                 "next x = edge x _;\n",
                                 "vlace:caller");
    const auto at  = f.instantiate(lib);
    for (const std::size_t key : {std::size_t{1}, facts / 2, facts})
      EXPECT_EQ(f.call(lib, at, "vlace:caller", "next", {anInt(key)}),
                std::vector<std::int64_t>{std::int64_t(key + 1)})
          << "key " << key << " of " << facts;
  }
}

TEST(PolyglotScaleTest, MixedChainsOfLinkedModules) {
  // Eight modules of M statements each, as ModuleGraphOfLinkedModules builds,
  // in two mixes: VLACE and VQL alternating, and VLACE with a Vicon module in
  // the middle of the chain.
  constexpr std::size_t kModules = 8;
  const auto chain = [](const std::string &shape, const auto langOf) {
    scale::report(scale::run("MIXED", shape, [&](Meter &m, std::size_t n) {
      const std::size_t per = std::max<std::size_t>(2, n / kModules);
      m.row.statements      = per * kModules;
      for (std::size_t k = 1; k <= kModules; ++k)
        m.install([&] { return publishChainModule(m.f, langOf(k), k, per - 1); });
      const auto set = m.f.context->moduleSet();
      ASSERT_TRUE(set) << set.error().message;
      const std::string path = "chain:m" + asText(kModules);
      const auto id          = m.f.context->lookup(*set, path);
      ASSERT_TRUE(id);
      Published top{*id, *set};
      const auto at = m.f.instantiate(top);
      m.expectCall("top", top, at, path, "top" + asText(kModules), {anInt(0)},
                   Answers{std::int64_t(kModules)});
    }));
  };
  chain("chain-8-vlace-vql", [](const std::size_t k) {
    return k % 2 == 1 ? Lang::Vlace : Lang::Vql;
  });
  chain("chain-8-vicon", [](const std::size_t k) {
    return k == kModules / 2 ? Lang::Vicon : Lang::Vlace;
  });
}

=======
/// Publishes a VPL module of @p n statements in a fresh context whose closure
/// cap is @p cap cells. Empty when it published, the refusal otherwise.
std::string vplModuleUnderCap(const std::uint32_t cap, const std::size_t n) {
  try {
    zigzag::vortex::RuntimeLimits limits;
    limits.moduleMaxClosureCells = cap;
    Polyglot f(limits);
    std::string src;
    for (std::size_t i = 1; i <= n; ++i)
      src += scale::letters(i) + " \u2190 " + asText(i) + "\n";
    src += scale::letters(n) + " + " + scale::letters(1);
    publishView(f, src, "vpl:cap");
    return {};
  } catch (const std::exception &error) {
    return error.what();
  }
}

/// The most statements that fit under @p cap: the answer of a bisection, so
/// the first size past it is refused and the one at it is not.
std::size_t largestVplModuleUnder(const std::uint32_t cap, std::size_t guess) {
  std::size_t pass = 0;
  std::size_t fail = 0;
  for (std::size_t n = std::max<std::size_t>(guess, 2); fail == 0; n *= 2)
    (vplModuleUnderCap(cap, n).empty() ? pass : fail) = n;
  while (fail - pass > 1) {
    const std::size_t mid = pass + (fail - pass) / 2;
    (vplModuleUnderCap(cap, mid).empty() ? pass : fail) = mid;
  }
  return pass;
}

TEST(PolyglotScaleTest, TheDefaultClosureCapIsFiveHundredThousandCells) {
  EXPECT_EQ(zigzag::vortex::RuntimeLimits{}.moduleMaxClosureCells, 500'000U);
}

TEST(PolyglotScaleTest, AModuleJustUnderTheClosureCapPassesAndJustOverIsRefused) {
  // The same bisection as the 500,000-cell boundary below, at a cap small
  // enough to run in every build.
  constexpr std::uint32_t kCap = 3'000;
  const std::size_t fits       = largestVplModuleUnder(kCap, 128);
  ASSERT_GT(fits, 100U);
  EXPECT_EQ(vplModuleUnderCap(kCap, fits), "");
  const std::string over = vplModuleUnderCap(kCap, fits + 1);
  EXPECT_THAT(over, testing::HasSubstr("the module closure exceeds 3000 cells"))
      << "refused at " << fits + 1 << " statements";
  std::printf("[scale] closure cap %u: %zu statements fit, %zu is refused\n",
              kCap, fits, fits + 1);
}

TEST(PolyglotScaleTest, TheDefaultClosureCapBoundaryAtFiveHundredThousandCells) {
  // Opt in: GLEDITOR_SCALE_MAX=100000 (a module near the cap takes about a
  // minute to publish at -O0). The statements per cell come from two small
  // caps, which predicts the size at the default cap; a module 2% under it
  // passes and one 2% over is refused.
  const char *max = std::getenv("GLEDITOR_SCALE_MAX");
  if (max == nullptr || std::strtoull(max, nullptr, 10) < 100'000)
    GTEST_SKIP() << "set GLEDITOR_SCALE_MAX=100000 for the 500,000-cell boundary";
  const std::size_t small = largestVplModuleUnder(3'000, 128);
  const std::size_t large = largestVplModuleUnder(6'000, small * 2);
  const double perStatement = 3'000.0 / double(large - small);
  const double fixed        = 3'000.0 - perStatement * double(small);
  const auto cap     = zigzag::vortex::RuntimeLimits{}.moduleMaxClosureCells;
  const auto fits    = static_cast<std::size_t>((double(cap) - fixed) / perStatement);
  std::printf("[scale] %.2f cells per statement, %.0f fixed: about %zu statements fit under %u cells\n",
              perStatement, fixed, fits, cap);
  EXPECT_EQ(vplModuleUnderCap(cap, fits - fits / 50), "");
  EXPECT_THAT(vplModuleUnderCap(cap, fits + fits / 50),
              testing::HasSubstr("the module closure exceeds 500000 cells"));
}

TEST(PolyglotScaleTest, AVqlExpressionPastTheTermLimitIsRefusedByName) {
  // 256 terms pass (VqlManyDefsAndLongExpression); a chain well past it is
  // refused by the budget, not by a stack overflow.
  Polyglot f;
  std::string src = "def pure total($a: Int): Int := $a";
  for (std::size_t i = 0; i < 1'200; ++i) src += " + 1";
  src += "; ##";
  try {
    publishVql(f, src, "vql:toolong", {"total"});
    ADD_FAILURE() << "a 1,200-term expression was admitted";
  } catch (const std::exception &error) {
    EXPECT_THAT(std::string{error.what()},
                testing::AnyOf(testing::HasSubstr("vql.expression.max_depth"),
                               testing::HasSubstr("AST depth budget exhausted")));
  }
}

>>>>>>> raise-limits
} // namespace
