/**
 * @file vql-shape-probe.cpp
 * @brief The section 2.5 probe of vql-shape-dispatch-design.md: what a shape
 * test costs when the shape is syntax (static lowering) against when it is a
 * held handle read by the ShapeHolds opcode, over one generated corpus.
 *
 * The corpus and the subjects are generated here, not fixtures. Compilation
 * is outside every timed region; only VM runs of a compiled program are
 * timed. A run tests every candidate of a rank, so figures are per run and per
 * candidate. Fuel is the arena work budget the run consumes, found by
 * bisecting the smallest budget under which the run still succeeds (the arena
 * exposes no counter), and is measured last in each case, after timing.
 */
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/shape_cells.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/arena_topology_copy.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using Clock = std::chrono::steady_clock;
using zigzag::CellRef;
using zigzag::DimVector;

/// Warm-up runs before timing, as the rank benchmark does.
constexpr std::size_t warmups = 5;
/// Cycle ceiling of a run; far above any corpus case so it never decides.
constexpr std::size_t cycleCeiling = 200'000'000;
/// Work budget the fuel bisection starts from.
constexpr std::size_t fuelCeiling = std::size_t{1} << 26;
/// Deepest nest of the corpus; the document's own figure for the probe.
constexpr std::size_t deepNest = 64;
/// The largest flat rule set, the design's own ceiling.
constexpr std::size_t maxRules = 4096;
/// Rounds a reclaim is timed over.
constexpr std::size_t reclaimRounds = 5;
/// Percentile used for the reported time.
constexpr std::size_t medianPercent = 50;

struct Options {
  std::size_t candidates{16};
  std::size_t repeats{31};
  bool reclaimOnly{false};
  bool s2{false};
  /// Only the S2 shapes whose name contains this text; empty runs them all.
  std::string s2Filter;
  bool growthOnly{false};
};

std::optional<Options> parseOptions(const int argc, char **argv) {
  Options options;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg{argv[i]};
    if (arg == "--help") {
      std::cout << "Usage: vql-shape-probe [--candidates N] [--repeats R]\n";
      return std::nullopt;
    }
    if (arg == "--s2-filter" && i + 1 < argc) {
      options.s2Filter = argv[++i];
      options.s2       = true;
      continue;
    }
    if (arg == "--s2") {
      options.s2 = true;
      continue;
    }
    if (arg == "--growth") {
      options.growthOnly = true;
      continue;
    }
    if (arg == "--reclaim-only") {
      options.reclaimOnly = true;
      continue;
    }
    if ((arg != "--candidates" && arg != "--repeats") || ++i == argc) {
      std::cerr << "bad option: " << arg << '\n';
      return std::nullopt;
    }
    std::size_t value = 0;
    const std::string_view v{argv[i]};
    const auto [end, error] =
        std::from_chars(v.data(), v.data() + v.size(), value);
    if (error != std::errc{} || end != v.data() + v.size() || value == 0) {
      std::cerr << "invalid positive integer for " << arg << '\n';
      return std::nullopt;
    }
    (arg == "--candidates" ? options.candidates : options.repeats) = value;
  }
  return options;
}

double microseconds(const Clock::duration duration) {
  return std::chrono::duration<double, std::micro>{duration}.count();
}

/// One corpus row: how to dress the candidates and the two spellings of the
/// same shape. `rules` is the text between the braces.
struct Row {
  std::string name;
  std::string rules;
  /// Links each candidate must carry for the shape to be asked of it.
  std::size_t presence{0};
  std::size_t valued{0};
  std::size_t nest{0};
  bool exactCandidates{false};
  /// Candidates whose first valued link carries a wrong value (early exit).
  bool missFirst{false};
  /// Rule target is the session variable $v instead of a literal.
  bool computed{false};
  /// Nest built by composing held shapes (`{ +d.n: $s0 }`) instead of writing
  /// one literal, which the frame-eligibility AST depth budget would refuse.
  bool composed{false};
  /// A path target: the one shape form the compiler lowers to ShapeHolds.
  bool pathTarget{false};
  /// Unrelated dimensions minted first, to price the by-name directory scan
  /// a run-time rule read pays (VortexCore::findDimension is linear).
  std::size_t extraDims{0};
};

struct Figure {
  bool ok{false};
  std::string error;
  std::size_t opcodes{0};
  std::size_t compileCells{0};
  std::size_t frameOps{0};
  std::uint64_t cycles{0};
  double medianUs{0};
  std::uint64_t fuel{0};
  std::size_t results{0};
  std::vector<CellRef> output;
};

/// One arena, engine and rank per row; both spellings run over it.
struct Bench {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  xanadu::vql::VQLEngine engine{core};
  std::vector<CellRef> members;
  const Options &options;
  std::size_t handleCells{0};

  Bench(const Row &row, const Options &opts) : options(opts) {
    for (std::size_t i = 0; i < row.extraDims; ++i)
      (void)engine.resolveDimension("d.x" + std::to_string(i));
    const auto items = engine.resolveDimension("d.items");
    const auto leaf  = [&](const CellRef owner, const zigzag::DimRef dim,
                          const std::string &text) {
      zigzag::expectWritten(
          arena.link(owner, dim, DimVector::POS, arena.makeCell(text)));
    };
    CellRef tail = core.home();
    for (std::size_t i = 0; i < options.candidates; ++i) {
      const CellRef member = arena.makeCell("m");
      zigzag::expectWritten(arena.link(tail, items, DimVector::POS, member));
      tail = member;
      members.push_back(member);
      for (std::size_t k = 0; k < row.presence; ++k)
        leaf(member, engine.resolveDimension("d.p" + std::to_string(k)), "v");
      for (std::size_t k = 0; k < row.valued; ++k) {
        const bool wrong = row.missFirst && k == 0 && i % 2 == 1;
        leaf(member, engine.resolveDimension("d.q" + std::to_string(k)),
             wrong ? "x" : "v" + std::to_string(k));
      }
      if (row.pathTarget) leaf(member, engine.resolveDimension("d.ref"), "v0");
      if (row.nest > 0) {
        const auto n = engine.resolveDimension("d.n");
        CellRef at   = member;
        for (std::size_t depth = 0; depth < row.nest; ++depth) {
          const CellRef next = arena.makeCell("n");
          zigzag::expectWritten(arena.link(at, n, DimVector::POS, next));
          at = next;
        }
        leaf(at, engine.resolveDimension("d.leaf"), "v");
      }
    }
    // A trailing cell so every candidate has its forward items link, which an
    // exact shape must name.
    zigzag::expectWritten(
        arena.link(tail, items, DimVector::POS, arena.makeCell("end")));
    if (row.computed) engine.setVariable("v", arena.makeCell("v0"));
  }

  /// Mints the shape as a handle and holds it as $held.
  bool hold(const Row &row, std::string &error) {
    const auto before  = arena.cellCount();
    std::string script = "let $s := { " + row.rules + " } return $s";
    if (row.composed) {
      script = "let $s0 := { +d.leaf }; ";
      for (std::size_t i = 1; i <= row.nest; ++i)
        script += "let $s" + std::to_string(i) + " := { +d.n: $s" +
                  std::to_string(i - 1) + " }; ";
      script += "return $s" + std::to_string(row.nest);
    }
    const auto made = engine.tryExecute(script);
    if (!made || made->size() != 1) {
      error = made ? "handle query returned no handle" : made.error().message;
      return false;
    }
    engine.setVariable("held", made->front());
    handleCells = arena.cellCount() - before;
    return true;
  }

  Figure measure(const std::string &query) {
    Figure figure;
    // Both modes run under the same (effectively unlimited) work budget so the
    // timed paths do the same accounting; the bisection below narrows it and
    // this restores it for whatever runs next on the arena.
    unlimited();
    zigzag::vortex::VortexVM vm(core);
    xanadu::vql::VQLCompiler compiler(engine.coordinator(), vm);
    xanadu::vql::CompilationOptions compilation;
    compilation.initialBindings = engine.variables();
    compilation.initialShapes   = engine.compilerShapes();
    compilation.limits.shape    = engine.shapeLimits();
    const auto cellsBefore      = arena.cellCount();
    xanadu::vql::CompilationResult compiled;
    try {
      compiled = compiler.compile(query, compilation);
    } catch (const std::exception &thrown) {
      figure.error = thrown.what();
      return figure;
    }
    if (!compiled.success || !compiled.entryOpcode || !compiled.cursor) {
      figure.error = compiled.errorMessage;
      return figure;
    }
    figure.compileCells = arena.cellCount() - cellsBefore;
    figure.opcodes      = compiled.generatedOpcodes.size();
    for (const auto op : compiled.generatedOpcodes) {
      const auto kind = vm.getOpcodeKind(op);
      if (kind == zigzag::vortex::OpcodeKind::InvokeFrame ||
          kind == zigzag::vortex::OpcodeKind::ReturnFrame)
        ++figure.frameOps;
    }
    const auto runOnce = [&]() -> std::optional<std::string> {
      vm.setCursorOpcode(*compiled.cursor, *compiled.entryOpcode);
      const auto result = vm.run(*compiled.cursor, cycleCeiling);
      if (!result.success) return result.errorMessage;
      return std::nullopt;
    };
    std::vector<double> times;
    for (std::size_t run = 0; run < warmups + options.repeats; ++run) {
      const auto cyclesBefore = vm.totalCycles();
      const auto start        = Clock::now();
      if (const auto failure = runOnce()) {
        figure.error = *failure;
        return figure;
      }
      const auto elapsed = Clock::now() - start;
      figure.cycles      = vm.totalCycles() - cyclesBefore;
      if (run >= warmups) times.push_back(microseconds(elapsed));
    }
    std::ranges::sort(times);
    figure.medianUs = times[times.size() * medianPercent / 100];
    for (const auto slot : compiled.resultSlots) {
      const auto cells = vm.resultCells(slot);
      figure.output.insert(figure.output.end(), cells.begin(), cells.end());
    }
    figure.results = figure.output.size();
    // Fuel: the smallest work budget under which a run still succeeds.
    const auto succeeds = [&](const std::size_t work) {
      arena.setExecutionLimits(std::numeric_limits<std::uint32_t>::max(), work,
                               std::numeric_limits<std::size_t>::max());
      return !runOnce().has_value();
    };
    std::size_t low = 0, high = fuelCeiling;
    while (low < high) {
      const std::size_t mid = low + (high - low) / 2;
      if (succeeds(mid)) {
        high = mid;
      } else {
        low = mid + 1;
      }
    }
    figure.fuel = low;
    figure.ok   = true;
    unlimited();
    return figure;
  }

  void unlimited() {
    arena.setExecutionLimits(std::numeric_limits<std::uint32_t>::max(),
                             fuelCeiling,
                             std::numeric_limits<std::size_t>::max());
  }

  /// The opcode alone, one run per candidate, as the VM's own tests drive it:
  /// ShapeHolds(candidate, handle, ceilings) -> Bool, no rank walk around it.
  Figure measureDirect() {
    Figure figure;
    unlimited();
    zigzag::vortex::VortexVM vm(core);
    const auto held = engine.getVariable("held");
    if (held.size() != 1) {
      figure.error = "no held handle";
      return figure;
    }
    const auto &limits = engine.shapeLimits();
    struct Call {
      CellRef cursor;
      CellRef op;
      CellRef out;
    };
    std::vector<Call> calls;
    for (const CellRef candidate : members) {
      const auto out = arena.makeCell();
      const auto op  = vm.mintOpcode(zigzag::vortex::OpcodeKind::ShapeHolds);
      core.bindInput(op, candidate);
      for (const auto operand :
           {static_cast<std::int64_t>(held.front()),
            static_cast<std::int64_t>(limits.maxRules),
            static_cast<std::int64_t>(limits.maxDepth),
            static_cast<std::int64_t>(limits.maxPathSteps)})
        core.bindInput(op, arena.makeScalarCell(operand));
      core.bindOutput(op, out);
      calls.push_back({vm.spawnCursor(op), op, out});
    }
    const auto runAll = [&]() -> std::optional<std::string> {
      for (const auto &call : calls) {
        vm.setCursorOpcode(call.cursor, call.op);
        const auto result = vm.step(call.cursor);
        if (!result.success) return result.errorMessage;
      }
      return std::nullopt;
    };
    std::vector<double> times;
    for (std::size_t run = 0; run < warmups + options.repeats; ++run) {
      const auto cyclesBefore = vm.totalCycles();
      const auto start        = Clock::now();
      if (const auto failure = runAll()) {
        figure.error = *failure;
        return figure;
      }
      const auto elapsed = Clock::now() - start;
      figure.cycles      = vm.totalCycles() - cyclesBefore;
      if (run >= warmups) times.push_back(microseconds(elapsed));
    }
    std::ranges::sort(times);
    figure.medianUs = times[times.size() * medianPercent / 100];
    for (const auto &call : calls) {
      const auto value = core.render(call.out);
      const auto *flag = value ? std::get_if<bool>(&*value) : nullptr;
      if (flag && *flag) figure.output.push_back(call.out);
    }
    figure.results      = figure.output.size();
    const auto succeeds = [&](const std::size_t work) {
      arena.setExecutionLimits(std::numeric_limits<std::uint32_t>::max(), work,
                               std::numeric_limits<std::size_t>::max());
      return !runAll().has_value();
    };
    std::size_t low = 0, high = fuelCeiling;
    while (low < high) {
      const std::size_t mid = low + (high - low) / 2;
      if (succeeds(mid)) {
        high = mid;
      } else {
        low = mid + 1;
      }
    }
    figure.fuel = low;
    figure.ok   = true;
    unlimited();
    return figure;
  }
};

std::string rulesOf(const Row &row) { return row.rules; }

std::vector<Row> corpus() {
  const auto flat = [](const std::size_t k) {
    std::string rules;
    for (std::size_t i = 0; i < k; ++i)
      rules += (i ? ", +d.p" : "+d.p") + std::to_string(i);
    return Row{.name     = "presence k=" + std::to_string(k),
               .rules    = rules,
               .presence = k};
  };
  const auto valued = [](const std::size_t k, const bool miss) {
    std::string rules;
    for (std::size_t i = 0; i < k; ++i)
      rules += (i ? ", +d.q" : "+d.q") + std::to_string(i) + ": \"v" +
               std::to_string(i) + "\"";
    return Row{.name =
                   std::string{miss ? "target-miss-first k=" : "target k="} +
                   std::to_string(k),
               .rules     = rules,
               .valued    = k,
               .missFirst = miss};
  };
  const auto nested = [](const std::size_t depth) {
    std::string open, close;
    for (std::size_t i = 0; i < depth; ++i) {
      open += "+d.n: { ";
      close += " }";
    }
    return Row{.name  = "nested depth=" + std::to_string(depth),
               .rules = open + "+d.leaf" + close,
               .nest  = depth};
  };
  std::vector<Row> rows;
  for (const auto k :
       {std::size_t{1}, std::size_t{8}, std::size_t{64}, maxRules})
    rows.push_back(flat(k));
  for (const auto k : {std::size_t{1}, std::size_t{8}, std::size_t{64}})
    rows.push_back(valued(k, false));
  rows.push_back(valued(64, true));
  for (const auto d : {std::size_t{1}, std::size_t{8}, std::size_t{16}}) {
    rows.push_back(nested(d));
  }
  for (const auto d : {std::size_t{8}, deepNest}) {
    auto row     = nested(d);
    row.name     = "nested composed depth=" + std::to_string(d);
    row.composed = true;
    rows.push_back(row);
  }
  {
    auto row      = flat(64);
    row.name      = "presence k=64, 4096 unrelated dims in the arena";
    row.extraDims = maxRules;
    rows.push_back(row);
  }
  {
    Row row;
    row.name     = "presence k=4096, one distinct dim repeated";
    row.presence = 1;
    for (std::size_t i = 0; i < maxRules; ++i)
      row.rules += (i ? ", +d.p0" : "+d.p0");
    rows.push_back(row);
  }
  {
    Row row;
    row.name       = "path target +d.q0: /+d.ref[1]";
    row.rules      = "+d.q0: /+d.ref[1]";
    row.valued     = 1;
    row.pathTarget = true;
    rows.push_back(row);
  }
  {
    auto row  = flat(8);
    row.name  = "wildcard-led {*, +d.p0..p7}";
    row.rules = "*, " + row.rules;
    rows.push_back(row);
  }
  {
    auto row  = flat(8);
    row.name  = "exact {!*, items, p0..p7}";
    row.rules = "!*, +d.items, ~d.items, " + row.rules;
    rows.push_back(row);
  }
  {
    auto row  = flat(64);
    row.name  = "exact {!*, items, p0..p63}";
    row.rules = "!*, +d.items, ~d.items, " + row.rules;
    rows.push_back(row);
  }
  {
    Row row;
    row.name     = "computed target +d.q0: $v";
    row.rules    = "+d.q0: $v";
    row.valued   = 1;
    row.computed = true;
    rows.push_back(row);
  }
  return rows;
}

void printHeader() {
  std::cout << "row\tmode\topcodes\tcompile_cells\tframe_ops\tops_per_run\t"
               "fuel_per_run\tus_per_run\tus_per_candidate\tops_per_cand\t"
               "fuel_per_cand\tpassing\thandle_cells\tagree\n";
}

void printFigure(const std::string &row, const std::string_view mode,
                 const Figure &figure, const std::size_t candidates,
                 const std::size_t handleCells, const std::string_view agree) {
  if (!figure.ok) {
    std::cout << row << '\t' << mode << "\tREFUSED: " << figure.error << '\n';
    return;
  }
  const auto n = static_cast<double>(candidates);
  std::cout << row << '\t' << mode << '\t' << figure.opcodes << '\t'
            << figure.compileCells << '\t' << figure.frameOps << '\t'
            << figure.cycles << '\t' << figure.fuel << '\t' << figure.medianUs
            << '\t' << figure.medianUs / n << '\t'
            << static_cast<double>(figure.cycles) / n << '\t'
            << static_cast<double>(figure.fuel) / n << '\t' << figure.results
            << '\t' << handleCells << '\t' << agree << '\n';
}

/// The deepest nested shape literal the parser and frame-eligibility walk
/// accept, against the shape-depth ceiling the setting names.
void literalDepthCeiling() {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  xanadu::vql::VQLEngine engine{core};
  std::size_t best = 0;
  for (std::size_t depth = 1; depth <= engine.shapeLimits().maxDepth; ++depth) {
    std::string open, close;
    for (std::size_t i = 0; i < depth; ++i) {
      open += "+d.n: { ";
      close += " }";
    }
    bool ok = false;
    try {
      ok = engine
               .tryExecute("let $s := { " + open + "+d.leaf" + close +
                           " } return $s")
               .has_value();
    } catch (const std::exception &) {
    }
    if (!ok) break;
    best = depth;
  }
  std::cout << "\n# deepest nested shape literal accepted: " << best
            << " (vql.shape.max_depth = " << engine.shapeLimits().maxDepth
            << ")\n";
}

/// R-C: what a collection costs with one held shape, against how much garbage
/// it clears, and that the held handle answers the same afterwards. The held
/// handle is pinned as the RECLAIM tests pin it (setVariable of the handle a
/// query returned); churn is unheld shapes minted and dropped.
void reclaimSweep(const Options &options) {
  std::cout << "\n# reclaim sweep: one held shape across a collection\n"
               "case\tcells_before\tcells_after\treclaim_us(median)\t"
               "answer_before\tanswer_after\n";
  struct Spec {
    std::string name;
    std::size_t rules;
    std::size_t churn;
  };
  constexpr std::size_t smallChurn = 50;
  constexpr std::size_t largeChurn = 2000;
  for (const auto &spec : {Spec{"1 rule, churn 50", 1, smallChurn},
                           Spec{"64 rules, churn 50", 64, smallChurn},
                           Spec{"4096 rules, churn 50", maxRules, smallChurn},
                           Spec{"1 rule, churn 2000", 1, largeChurn}}) {
    std::vector<double> times;
    std::size_t before = 0, after = 0;
    std::string answerBefore, answerAfter;
    for (std::size_t round = 0; round < reclaimRounds; ++round) {
      Row row;
      row.name     = "reclaim";
      row.presence = spec.rules;
      Bench bench(row, options);
      // No collection until the probe asks for one.
      bench.engine.setShapeLimits(
          {.reclaimTriggerCells = std::size_t{1} << 30});
      std::string rules;
      for (std::size_t i = 0; i < spec.rules; ++i)
        rules += (i ? ", +d.p" : "+d.p") + std::to_string(i);
      row.rules = rules;
      std::string error;
      bool made = false;
      try {
        made = bench.hold(row, error);
      } catch (const std::exception &thrown) {
        error = thrown.what();
      }
      if (!made) {
        std::cout << spec.name << "\tREFUSED: " << error << '\n';
        return;
      }
      for (std::size_t churn = 0; churn < spec.churn; ++churn)
        (void)bench.engine.tryExecute("let $t := { +d.junk" +
                                      std::to_string(churn) + " } return $t");
      const auto answerOf = [&] {
        try {
          const auto result = bench.engine.tryExecute("##/d.items[$held]");
          return result ? std::to_string(result->size())
                        : "refused: " + result.error().message;
        } catch (const std::exception &thrown) {
          return std::string{"threw: "} + thrown.what();
        }
      };
      answerBefore = answerOf();
      std::vector<CellRef> none;
      const auto start  = Clock::now();
      const auto report = bench.engine.reclaim(none);
      const auto spent  = Clock::now() - start;
      if (!report) {
        std::cout << spec.name << "\tDECLINED: "
                  << xanadu::vql::VQLEngine::toString(report.error().reason)
                  << '\n';
        return;
      }
      before = report->cellsBefore;
      after  = report->cellsAfter;
      times.push_back(microseconds(spent));
      answerAfter = answerOf();
    }
    std::ranges::sort(times);
    std::cout << spec.name << '\t' << before << '\t' << after << '\t'
              << times[times.size() / 2] << '\t' << answerBefore << '\t'
              << answerAfter << '\n';
  }
}

// ---------------------------------------------------------------------------
// Spike S2 (design section 7.1): what a run-time shape costs `project` and
// `apply_shape`. The prototype is probe-only: a reader that folds a shape's
// rule rank on d.vql.rule, as compile_semantic_shape.cpp folds the syntax, and
// hands the result to the same copyTopology (project) or to the arena's own
// unlink and link (apply_shape). Nothing in the core is edited.
// ---------------------------------------------------------------------------

/// Cycles one rule read charges: the ShapeHolds precedent (design 2.6.7), so
/// the fold is priced as P2 would be.
constexpr std::size_t cyclesPerRuleRead = 1;
/// The 10x exclusion of the owner's ratio (design 11.1).
constexpr std::size_t exclusionFactor = 10;
/// Warm-up runs of the S2 mode; each run is made under a mark and released.
constexpr std::size_t s2Warmups = 2;
/// Rule counts from here up copy a topology once per selected edge per cell, so
/// a run takes seconds; those rows are timed fewer times and run only over
/// subjects up to the cell cap below. The ratio only falls as cells grow, so
/// the cap leaves the worst case in. A time cap, not a design bound.
constexpr std::size_t largeRuleCount = 1024;
constexpr std::size_t largeCellCap   = 1100;
constexpr std::size_t largeRepeats   = 5;

struct S2Shape {
  std::string name;
  std::string rules;
  std::size_t ruleCount{0};
  bool assigns{false};
};

struct S2Subjects {
  std::size_t count{1};
  std::size_t valence{2};
};

/// Cells the fixture holds for the subjects: the rank members, their leaves
/// and the rank's closing cell.
std::size_t subjectCells(const S2Subjects &subjects) {
  return subjects.count * (1 + subjects.valence) + 1;
}

struct S2Fixture {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  xanadu::vql::VQLEngine engine{core};
  std::vector<CellRef> members;
  /// What `##/d.items` answers: the members and the closing cell.
  std::vector<CellRef> rank;

  S2Fixture(const S2Subjects &subjects, const std::size_t dimensions) {
    const auto items = engine.resolveDimension("d.items");
    std::vector<zigzag::DimRef> dims;
    for (std::size_t k = 0; k < std::max(dimensions, subjects.valence); ++k)
      dims.push_back(engine.resolveDimension("d.p" + std::to_string(k)));
    CellRef tail = core.home();
    for (std::size_t i = 0; i < subjects.count; ++i) {
      const CellRef member = arena.makeCell("m");
      zigzag::expectWritten(arena.link(tail, items, DimVector::POS, member));
      tail = member;
      members.push_back(member);
      for (std::size_t k = 0; k < subjects.valence; ++k)
        zigzag::expectWritten(
            arena.link(member, dims[k], DimVector::POS, arena.makeCell("v")));
    }
    const CellRef end = arena.makeCell("end");
    zigzag::expectWritten(arena.link(tail, items, DimVector::POS, end));
    rank = members;
    rank.push_back(end);
  }
};

/// A form of the reachable structure that does not depend on cell numbers:
/// cells numbered in discovery order, each with its text and its sorted edges.
/// Two copies are structurally identical exactly when these strings are.
std::string canonical(const zigzag::ArenaManifold &arena,
                      const std::vector<CellRef> &starts) {
  std::map<CellRef, std::size_t> ids;
  std::vector<CellRef> order;
  const auto visit = [&](const CellRef cell) {
    if (ids.emplace(cell, ids.size()).second) order.push_back(cell);
  };
  for (const CellRef start : starts) visit(start);
  std::string out;
  for (std::size_t at = 0; at < order.size(); ++at) {
    const CellRef cell = order[at];
    std::vector<std::string> edges;
    for (const auto &link : arena.dimensionsOf(cell))
      for (const auto direction : {DimVector::POS, DimVector::NEG})
        if (const auto next = link.neighbor(direction)) {
          visit(*next);
          edges.push_back(std::to_string(link.dim) +
                          (direction == DimVector::POS ? "+" : "-") +
                          std::to_string(ids[*next]));
        }
    std::ranges::sort(edges);
    out += "[" + arena.textOf(cell) + "|";
    for (const auto &edge : edges) out += edge + ",";
    out += "]";
  }
  return out;
}

/// What the run-time reader leaves behind for the consumer.
struct Folded {
  zigzag::EdgeSelection selection;
  /// apply_shape: the link mask as the planner states it.
  bool keepByDefault{false};
  std::map<zigzag::DimRef, std::array<std::optional<bool>, 2>> masks;
  struct Assignment {
    zigzag::DirectedDim edge;
    CellRef target;
  };
  std::vector<Assignment> assignments;
};

struct FoldStats {
  std::size_t rulesRead{0};
  std::size_t targetsRead{0};
};

/// The test-only reader: the rule rank of @p handle folded as the compiler
/// folds the rules of a literal. Charges one unit of work per rule (and per
/// target read) and counts rules, as ShapeHolds does. A project fold refuses a
/// target as the static path does; an apply fold collects the assignments.
std::expected<Folded, std::string>
foldRules(zigzag::vortex::VortexCore &core,
          const xanadu::vql::ShapeDimensions &dims, const CellRef handle,
          const bool forApply, FoldStats &stats) {
  auto &arena = core.arena();
  if (!xanadu::vql::carriesShapeMarker(arena, handle))
    return std::unexpected{std::string{"S2: not a shape handle"}};
  if (const auto stale = xanadu::vql::staleShapeReason(arena, dims, handle))
    return std::unexpected{*stale};
  Folded folded;
  const auto first = arena.linked(handle, dims.rule, DimVector::POS);
  if (!first) return folded;
  const auto forget = [](std::vector<zigzag::DirectedDim> &edges,
                         const zigzag::DirectedDim edge) {
    std::erase(edges, edge);
  };
  for (const CellRef cell : zigzag::rank(arena, *first, dims.rule)) {
    ++stats.rulesRead;
    arena.consumeWork();
    const auto flag = [&](const zigzag::DimRef dimension) {
      return arena.linked(cell, dimension, DimVector::POS)
          .and_then([&](const CellRef value) { return arena.asBool(value); });
    };
    const auto kindCell = arena.linked(cell, dims.kind, DimVector::POS);
    const auto negated  = flag(dims.neg);
    const auto bidir    = flag(dims.bidir);
    const auto sign     = arena.linked(cell, dims.dir, DimVector::POS)
                          .and_then([&](const CellRef value) {
                            return arena.asInt64(value);
                          });
    if (!kindCell || !negated || !bidir || !sign)
      return std::unexpected{std::string{"S2: a shape rule is damaged"}};
    const std::string kind = arena.textOf(*kindCell);
    if (kind == xanadu::vql::shapeKindWildcard) {
      folded.selection.everything = !*negated;
      folded.selection.add.clear();
      folded.selection.remove.clear();
      folded.keepByDefault = !*negated;
      folded.masks.clear();
      if (forApply) folded.assignments.clear();
      continue;
    }
    if (kind != xanadu::vql::shapeKindDim)
      return std::unexpected{
          std::string{"S2: only wildcard and dimension rules fold"}};
    const auto dimension =
        xanadu::vql::readDimensionEdge(arena, dims.dim, cell, "a shape rule");
    if (!dimension) return std::unexpected{dimension.error()};
    const auto target = arena.linked(cell, dims.target, DimVector::POS);
    if (!forApply && target)
      return std::unexpected{std::string{"project accepts dimension masks"}};
    const auto direction = zigzag::fromSign(*sign);
    const auto fold      = [&](const DimVector toward) {
      const zigzag::DirectedDim edge{*dimension, toward};
      forget(folded.selection.add, edge);
      forget(folded.selection.remove, edge);
      (*negated ? folded.selection.remove : folded.selection.add)
          .push_back(edge);
    };
    fold(direction);
    if (*bidir)
      fold(direction == DimVector::POS ? DimVector::NEG : DimVector::POS);
    if (!forApply) continue;
    auto &mask = folded.masks[*dimension];
    if (*negated)
      mask = {false, false};
    else if (*bidir)
      mask = {true, true};
    else
      mask[direction == DimVector::POS ? 0 : 1] = true;
    std::erase_if(folded.assignments, [&](const Folded::Assignment &held) {
      return held.edge == zigzag::DirectedDim{*dimension, direction};
    });
    if (target && !*negated) {
      ++stats.targetsRead;
      arena.consumeWork();
      folded.assignments.push_back({{*dimension, direction}, *target});
    }
  }
  return folded;
}

/// The mask applied as VqlMaskLinks does for a plain local owner: every link
/// the mask does not keep is unlinked. Probe-side emulation over the public
/// arena API; it is not the opcode.
void applyMask(zigzag::ArenaManifold &arena, const Folded &folded,
               const CellRef owner) {
  const auto run = arena.dimensionsOf(owner);
  const std::vector<zigzag::DimLink> snapshot(run.begin(), run.end());
  for (const auto &link : snapshot)
    for (const auto direction : {DimVector::POS, DimVector::NEG}) {
      if (!link.neighbor(direction)) continue;
      const auto rule = folded.masks.find(link.dim);
      const auto side = direction == DimVector::POS ? 0U : 1U;
      const bool keep = rule != folded.masks.end()
                            ? rule->second[side].value_or(folded.keepByDefault)
                            : folded.keepByDefault;
      if (!keep)
        zigzag::expectWritten(arena.unlink(owner, link.dim, direction));
    }
}

double medianOf(std::vector<double> values) {
  std::ranges::sort(values);
  return values.empty() ? 0.0 : values[values.size() / 2];
}

/// The smallest work budget under which @p run succeeds: doubled until it
/// does, then bisected, as the rest of the probe finds fuel.
std::size_t fuelOf(zigzag::ArenaManifold &arena,
                   const std::function<bool()> &run) {
  const auto succeeds = [&](const std::size_t work) {
    arena.setExecutionLimits(std::numeric_limits<std::uint32_t>::max(), work,
                             std::numeric_limits<std::size_t>::max());
    return run();
  };
  std::size_t high = 1;
  while (high < fuelCeiling && !succeeds(high)) high *= 2;
  std::size_t low = high / 2;
  while (low < high) {
    const std::size_t mid = low + (high - low) / 2;
    if (succeeds(mid))
      high = mid;
    else
      low = mid + 1;
  }
  arena.setExecutionLimits(std::numeric_limits<std::uint32_t>::max(),
                           fuelCeiling,
                           std::numeric_limits<std::size_t>::max());
  return low;
}

struct S2Result {
  std::string shape;
  S2Subjects subjects;
  std::size_t ruleCount{0};
  std::size_t cells{0};
  bool excluded{false};
  bool ran{false};
  bool agrees{false};
  std::string note;
  std::uint64_t staticCycles{0}, foldCycles{0};
  std::size_t staticFuel{0}, foldFuel{0}, copyFuel{0};
  double staticUs{0}, foldUs{0}, copyUs{0};
  std::size_t cellsMinted{0};
  bool rollbackOk{true};
  std::size_t linksChanged{0};
};

/// Runs @p timed under a mark `repeats` times and answers the median; each run
/// is released so the arena is the same for the next. Negative on a failure.
double timedUnderMark(zigzag::ArenaManifold &arena, const std::size_t repeats,
                      const std::function<bool()> &timed) {
  std::vector<double> times;
  for (std::size_t run = 0; run < s2Warmups + repeats; ++run) {
    const auto mark  = arena.mark();
    const auto start = Clock::now();
    const bool ok    = timed();
    const auto spent = Clock::now() - start;
    (void)arena.release(mark);
    if (!ok) return -1;
    if (run >= s2Warmups) times.push_back(microseconds(spent));
  }
  return medianOf(times);
}

S2Result runS2Case(const S2Shape &shape, const S2Subjects &subjects,
                   const Options &options) {
  S2Result result{.shape     = shape.name,
                  .subjects  = subjects,
                  .ruleCount = shape.ruleCount,
                  .cells     = subjectCells(subjects)};
  result.excluded = shape.ruleCount > exclusionFactor * result.cells;
  S2Fixture fixture(subjects, shape.ruleCount);
  auto &arena = fixture.arena;
  auto &core  = fixture.core;
  arena.setExecutionLimits(std::numeric_limits<std::uint32_t>::max(),
                           fuelCeiling,
                           std::numeric_limits<std::size_t>::max());

  // The handle, minted as the S1 probe mints it; both paths see one shape.
  const auto made =
      fixture.engine.tryExecute("let $s := { " + shape.rules + " } return $s");
  if (!made || made->size() != 1) {
    result.note = made ? "handle mint returned no handle"
                       : "handle mint refused: " + made.error().message;
    return result;
  }
  const CellRef handle = made->front();
  const auto dims      = xanadu::vql::findShapeDimensions(core);
  if (!dims) {
    result.note = "no shape dimensions";
    return result;
  }

  // The static program: the literal lowered at compile time.
  const std::string query =
      std::string{shape.assigns ? "apply_shape" : "project"} +
      "(##/d.items, { " + shape.rules + " })";
  zigzag::vortex::VortexVM vm(core);
  xanadu::vql::VQLCompiler compiler(fixture.engine.coordinator(), vm);
  xanadu::vql::CompilationOptions compilation;
  compilation.initialBindings = fixture.engine.variables();
  compilation.initialShapes   = fixture.engine.compilerShapes();
  compilation.limits.shape    = fixture.engine.shapeLimits();
  xanadu::vql::CompilationResult compiled;
  try {
    compiled = compiler.compile(query, compilation);
  } catch (const std::exception &thrown) {
    result.note = std::string{"static path refused: "} + thrown.what();
    return result;
  }
  if (!compiled.success || !compiled.entryOpcode || !compiled.cursor) {
    result.note = "static path refused: " + compiled.errorMessage;
    return result;
  }
  const auto runStatic = [&]() -> bool {
    vm.setCursorOpcode(*compiled.cursor, *compiled.entryOpcode);
    return vm.run(*compiled.cursor, cycleCeiling).success;
  };

  // apply_shape: the real ApplyShape opcode, which a second engine (one whose
  // table has no record of the handle) lowers `apply_shape($subjects, $held)`
  // to. The prototype fold below stands for project only.
  xanadu::vql::VQLEngine opcodeEngine(core);
  zigzag::vortex::VortexVM opcodeVm(core);
  xanadu::vql::CompilationResult opcodeCompiled;
  if (shape.assigns) {
    opcodeEngine.setVariable("held", handle);
    xanadu::vql::VQLCompiler opcodeCompiler(opcodeEngine.coordinator(),
                                            opcodeVm);
    xanadu::vql::CompilationOptions opcodeOptions;
    opcodeOptions.initialBindings = opcodeEngine.variables();
    opcodeOptions.initialShapes   = opcodeEngine.compilerShapes();
    opcodeOptions.limits.shape    = opcodeEngine.shapeLimits();
    try {
      opcodeCompiled = opcodeCompiler.compile("apply_shape(##/d.items, $held)",
                                              opcodeOptions);
    } catch (const std::exception &thrown) {
      result.note = std::string{"opcode path refused: "} + thrown.what();
      return result;
    }
    if (!opcodeCompiled.success || !opcodeCompiled.entryOpcode ||
        !opcodeCompiled.cursor ||
        opcodeCompiled.disassembly.find("APPLYSHAPE") == std::string::npos) {
      result.note = "opcode path not lowered: " + opcodeCompiled.errorMessage;
      return result;
    }
  }
  const auto runOpcode = [&]() -> bool {
    opcodeVm.setCursorOpcode(*opcodeCompiled.cursor,
                             *opcodeCompiled.entryOpcode);
    return opcodeVm.run(*opcodeCompiled.cursor, cycleCeiling).success;
  };

  // Cycles of one run, and the structure it leaves, taken under a mark.
  std::string staticShape;
  {
    const auto mark         = arena.mark();
    const auto cyclesBefore = vm.totalCycles();
    const auto cellsBefore  = arena.cellCount();
    if (!runStatic()) {
      result.note = "static run failed";
      (void)arena.release(mark);
      return result;
    }
    result.staticCycles = vm.totalCycles() - cyclesBefore;
    result.cellsMinted  = arena.cellCount() - cellsBefore;
    std::vector<CellRef> out;
    for (const auto slot : compiled.resultSlots)
      for (const CellRef cell : vm.resultCells(slot)) out.push_back(cell);
    staticShape =
        shape.assigns ? canonical(arena, fixture.rank) : canonical(arena, out);
    (void)arena.release(mark);
  }

  // The prototype's output over the same arena, and the differential.
  FoldStats stats;
  std::string protoShape;
  if (shape.assigns) {
    const auto mark         = arena.mark();
    const auto cyclesBefore = opcodeVm.totalCycles();
    if (!runOpcode()) {
      result.note = "opcode run failed";
      (void)arena.release(mark);
      return result;
    }
    result.foldCycles   = opcodeVm.totalCycles() - cyclesBefore;
    protoShape          = canonical(arena, fixture.rank);
    result.linksChanged = 0;
    (void)arena.release(mark);
  } else {
    const auto mark   = arena.mark();
    const auto folded = foldRules(core, *dims, handle, shape.assigns, stats);
    if (!folded) {
      result.note = "prototype refused: " + folded.error();
      (void)arena.release(mark);
      return result;
    }
    if (shape.assigns) {
      for (const CellRef member : fixture.rank) {
        std::vector<CellRef> targets;
        for (const auto &assignment : folded->assignments)
          targets.push_back(arena.makeCell(arena.textOf(assignment.target)));
        applyMask(arena, *folded, member);
        for (std::size_t i = 0; i < folded->assignments.size(); ++i) {
          const auto &edge = folded->assignments[i].edge;
          zigzag::expectWritten(
              arena.link(member, edge.dim, edge.dir, targets[i]));
        }
        result.linksChanged += folded->assignments.size();
      }
      protoShape = canonical(arena, fixture.rank);
    } else {
      const auto copied = zigzag::copyTopology(
          arena, fixture.rank, folded->selection, core.dims().clone,
          core.dims().runtimeObjectClaim);
      if (!copied) {
        result.note = "prototype copy refused";
        (void)arena.release(mark);
        return result;
      }
      protoShape = canonical(arena, *copied);
    }
    (void)arena.release(mark);
  }
  result.agrees = staticShape == protoShape;
  if (!result.agrees && std::getenv("S2_DEBUG"))
    std::cerr << "static: " << staticShape << "\nproto:  " << protoShape
              << '\n';
  if (!shape.assigns) result.foldCycles = stats.rulesRead * cyclesPerRuleRead;

  // Rollback: after a release the subjects are as they were.
  {
    const auto before = canonical(arena, fixture.members);
    const auto cells  = arena.cellCount();
    const auto mark   = arena.mark();
    (void)runStatic();
    (void)arena.release(mark);
    result.rollbackOk = before == canonical(arena, fixture.members) &&
                        cells == arena.cellCount();
  }

  // Fuel: the whole static program, the fold alone, and (project) the copy.
  const auto underMark = [&arena](const std::function<bool()> &body) {
    return [&arena, body]() -> bool {
      const auto mark = arena.mark();
      bool ok         = false;
      try {
        ok = body();
      } catch (const std::exception &) {
        ok = false;
      }
      (void)arena.release(mark);
      return ok;
    };
  };
  const auto foldOnce = [&]() -> bool {
    FoldStats scratch;
    try {
      return foldRules(core, *dims, handle, shape.assigns, scratch).has_value();
    } catch (const std::exception &) {
      return false;
    }
  };
  result.staticFuel = fuelOf(arena, underMark(runStatic));
  result.foldFuel   = shape.assigns ? fuelOf(arena, underMark(runOpcode))
                                    : fuelOf(arena, foldOnce);

  result.staticUs =
      timedUnderMark(arena, options.repeats, [&] { return runStatic(); });
  {
    std::vector<double> times;
    if (shape.assigns) {
      result.foldUs =
          timedUnderMark(arena, options.repeats, [&] { return runOpcode(); });
    } else {
      for (std::size_t run = 0; run < s2Warmups + options.repeats; ++run) {
        const auto start = Clock::now();
        const bool ok    = foldOnce();
        const auto spent = Clock::now() - start;
        if (!ok) return result;
        if (run >= s2Warmups) times.push_back(microseconds(spent));
      }
      result.foldUs = medianOf(times);
    }
  }
  if (!shape.assigns) {
    FoldStats scratch;
    const auto folded   = foldRules(core, *dims, handle, false, scratch);
    const auto copyOnce = [&]() -> bool {
      return zigzag::copyTopology(arena, fixture.rank, folded->selection,
                                  core.dims().clone,
                                  core.dims().runtimeObjectClaim)
          .has_value();
    };
    result.copyFuel = fuelOf(arena, underMark(copyOnce));
    result.copyUs   = timedUnderMark(arena, options.repeats, copyOnce);
  }
  result.ran = true;
  return result;
}

std::string flatRules(const std::string_view prefix, const std::size_t k,
                      const std::string_view lead   = {},
                      const std::string_view target = {}) {
  std::string rules{lead};
  for (std::size_t i = 0; i < k; ++i)
    rules += (rules.empty() ? "" : ", ") + std::string{prefix} + "d.p" +
             std::to_string(i) + std::string{target};
  return rules;
}

std::vector<S2Shape> s2Shapes() {
  std::vector<S2Shape> shapes;
  const auto add = [&](std::string name, std::string rules,
                       const std::size_t count, const bool assigns) {
    shapes.push_back({std::move(name), std::move(rules), count, assigns});
  };
  for (const auto k :
       {std::size_t{1}, std::size_t{8}, std::size_t{64}, maxRules})
    add("presence k=" + std::to_string(k), flatRules("+", k), k, false);
  for (const auto k : {std::size_t{8}, std::size_t{64}}) {
    add("wildcard-led negated k=" + std::to_string(k), flatRules("!", k, "*"),
        k + 1, false);
    add("exact {!*, +...} k=" + std::to_string(k), flatRules("+", k, "!*"),
        k + 1, false);
    add("bidirectional k=" + std::to_string(k), flatRules("~", k), k, false);
  }
  for (const auto k : {std::size_t{1}, std::size_t{8}, std::size_t{64}}) {
    add("assign, wildcard-led k=" + std::to_string(k),
        flatRules("+", k, "*", ": \"w\""), k + 1, true);
    add("assign, masking k=" + std::to_string(k),
        flatRules("+", k, {}, ": \"w\""), k, true);
  }
  return shapes;
}

void runS2(const Options &options) {
  std::cout << "# S2: run-time rule-reading overhead against the static "
               "operation. cycles are VM totalCycles; fuel is the smallest "
               "arena work budget; us is the median of "
            << options.repeats << " runs\n"
            << "shape\tsubjects\tvalence\trules\tcells\texcluded\tagree\t"
               "rollback\tstatic_cycles\tfold_cycles\tstatic_fuel\tfold_fuel\t"
               "copy_fuel\tstatic_us\tfold_us\tcopy_us\tcells_minted\t"
               "links_changed\tnote\n";
  const std::vector<S2Subjects> subjectSets{
      {1, 2}, {1, 16}, {16, 2}, {16, 16}, {16, 64}, {256, 16}, {256, 64}};
  for (const auto &shape : s2Shapes())
    for (const auto &subjects : subjectSets) {
      if (!options.s2Filter.empty() && !shape.name.contains(options.s2Filter))
        continue;
      if (shape.assigns && subjects.count > 16) continue;
      const bool large = shape.ruleCount >= largeRuleCount;
      if (large && subjectCells(subjects) > largeCellCap) continue;
      Options used = options;
      if (large) used.repeats = std::min(used.repeats, largeRepeats);
      S2Result r;
      try {
        r = runS2Case(shape, subjects, used);
      } catch (const std::exception &thrown) {
        r.shape    = shape.name;
        r.subjects = subjects;
        r.note     = std::string{"threw: "} + thrown.what();
      }
      std::cout << r.shape << '\t' << r.subjects.count << '\t'
                << r.subjects.valence << '\t' << r.ruleCount << '\t' << r.cells
                << '\t' << (r.excluded ? "excluded" : "scored") << '\t'
                << (r.ran ? (r.agrees ? "yes" : "NO") : "-") << '\t'
                << (r.rollbackOk ? "ok" : "BROKEN") << '\t' << r.staticCycles
                << '\t' << r.foldCycles << '\t' << r.staticFuel << '\t'
                << r.foldFuel << '\t' << r.copyFuel << '\t' << r.staticUs
                << '\t' << r.foldUs << '\t' << r.copyUs << '\t' << r.cellsMinted
                << '\t' << r.linksChanged << '\t' << r.note << '\n';
    }
}

/// Arena growth of nested shapes against depth, split into minting the handle,
/// compiling and running a query that applies it, and what a collection leaves
/// when only the final handle is held. Composed nests re-write the whole inner
/// shape at each level (nest() in captureShapeTarget), so the mint total is
/// expected to grow with the square of the depth, the literal nest with the
/// depth.
void growthSweep(const Options &options) {
  std::cout << "\n# arena growth, cells added\n"
               "kind\tdepth\tmint\tcompile\teval\tarena_after_mint\t"
               "reclaim_all_vars\treclaim_held_only\tmint/depth^2\n";
  const auto run = [&](const bool composed, const std::size_t depth) {
    const char *kind = composed ? "composed" : "literal";
    Row row;
    row.name     = "growth";
    row.nest     = depth;
    row.composed = composed;
    if (!composed) {
      std::string open, close;
      for (std::size_t i = 0; i < depth; ++i) {
        open += "+d.n: { ";
        close += " }";
      }
      row.rules = open + "+d.leaf" + close;
    }
    auto local       = options;
    local.candidates = 1;
    Bench bench(row, local);
    bench.engine.setShapeLimits({.reclaimTriggerCells = std::size_t{1} << 30});
    // The first shape of a session names the d.vql.* dimensions, which keeps
    // that query's program and pins the arena below it; warm up so the nest
    // under test is not that query.
    (void)bench.engine.tryExecute("let $warm := { +d.warm } return $warm");
    bench.engine.clearVariables();
    std::string error;
    try {
      if (!bench.hold(row, error)) {
        std::cout << kind << '\t' << depth << "\tREFUSED: " << error << '\n';
        return;
      }
    } catch (const std::exception &thrown) {
      std::cout << kind << '\t' << depth << "\tREFUSED: " << thrown.what()
                << '\n';
      return;
    }
    const auto mint   = bench.handleCells;
    const auto figure = bench.measure("##/d.items[$held]");
    if (!figure.ok)
      std::cout << "# " << kind << ' ' << depth
                << " apply not measured: " << figure.error << '\n';
    const auto beforeEval = bench.arena.cellCount();
    (void)bench.engine.tryExecute("##/d.items[$held]");
    const auto eval = bench.arena.cellCount() - beforeEval;
    // The measurements above touch the arena outside the engine, which pins
    // everything below (beginQuery), so a collection is read from a second,
    // untouched session.
    Bench clean(row, local);
    clean.engine.setShapeLimits({.reclaimTriggerCells = std::size_t{1} << 30});
    (void)clean.engine.tryExecute("let $warm := { +d.warm } return $warm");
    clean.engine.clearVariables();
    (void)clean.hold(row, error);
    std::vector<CellRef> none;
    const auto kept = clean.arena.cellCount();
    const auto all  = clean.engine.reclaim(none);
    // The $s_i of a composed nest are session variables and so roots. Dropping
    // all but the final handle says what is a lasting leak once the session no
    // longer names the intermediates.
    const auto held = clean.engine.getVariable("held");
    clean.engine.clearVariables();
    clean.engine.setVariable("held", held);
    const auto dropped = clean.engine.reclaim(none);
    const auto text    = [](const auto &report) {
      return report ? std::to_string(report->cellsAfter)
                       : std::string{"declined"};
    };
    std::cout << kind << '\t' << depth << '\t' << mint << '\t'
              << figure.compileCells << '\t' << eval << '\t' << kept << '\t'
              << text(all) << '\t' << text(dropped) << '\t'
              << static_cast<double>(mint) / static_cast<double>(depth * depth)
              << '\n';
  };
  for (const std::size_t d : {1, 2, 4, 8, 16, 32, 48, 49, 64}) run(false, d);
  for (const std::size_t d : {1, 2, 4, 8, 16, 32, 64}) run(true, d);
}

} // namespace

int main(const int argc, char **argv) {
  const auto options = parseOptions(argc, argv);
  if (!options)
    return argc > 1 && std::string_view{argv[1]} == "--help" ? 0 : 2;
  std::cout << std::unitbuf;
  std::cout << "# candidates per run: " << options->candidates
            << ", timed repeats: " << options->repeats << '\n';
  if (options->s2) {
    runS2(*options);
    return 0;
  }
  if (options->growthOnly) {
    growthSweep(*options);
    return 0;
  }
  if (options->reclaimOnly) {
    reclaimSweep(*options);
    return 0;
  }
  printHeader();
  for (const auto &row : corpus()) {
    Bench bench(row, *options);
    const auto baseline = bench.measure("##/d.items[true]");
    printFigure(row.name, "rank only (baseline)", baseline, options->candidates,
                0, "-");
    const auto asRule = [&] { return "##/d.items[{ " + rulesOf(row) + " }]"; };
    std::string error;
    bool held = false;
    try {
      held = bench.hold(row, error);
    } catch (const std::exception &thrown) {
      error = thrown.what();
    }
    if (!held) {
      std::cout << row.name << "\tHANDLE MINT REFUSED: " << error << '\n';
      continue;
    }
    Figure staticFig;
    if (row.composed) {
      std::string script;
      script = "let $s0 := { +d.leaf }; ";
      for (std::size_t i = 1; i <= row.nest; ++i)
        script += "let $s" + std::to_string(i) + " := { +d.n: $s" +
                  std::to_string(i - 1) + " }; ";
      // The held handle's table entry is what static lowering expands.
      staticFig = bench.measure("##/d.items[$held]");
    } else if (row.pathTarget) {
      staticFig = bench.measure(asRule());
    } else {
      staticFig = bench.measure(asRule());
    }
    const auto direct = bench.measureDirect();
    const std::string agree =
        staticFig.ok && direct.ok
            ? (staticFig.results == direct.results ? "yes" : "NO")
            : "n/a";
    printFigure(row.name, "static", staticFig, options->candidates, 0, agree);
    printFigure(row.name, "ShapeHolds alone (per candidate)", direct,
                options->candidates, bench.handleCells, agree);
    if (row.pathTarget) {
      const auto compiled = bench.measure("##/d.items[$held]");
      printFigure(row.name, "ShapeHolds e2e (compiled)", compiled,
                  options->candidates, bench.handleCells, "-");
    } else if (!row.composed) {
      // What the compiler does today with a held non-path shape.
      printFigure(row.name, "held via [$held] (compiled)",
                  bench.measure("##/d.items[$held]"), options->candidates,
                  bench.handleCells, "-");
    }
  }
  literalDepthCeiling();
  reclaimSweep(*options);
  return 0;
}
