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
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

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
    const auto mint       = bench.handleCells;
    const auto figure     = bench.measure("##/d.items[$held]");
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
  for (const std::size_t d : {1, 2, 4, 8, 16, 32, 48, 49, 64})
    run(false, d);
  for (const std::size_t d : {1, 2, 4, 8, 16, 32, 64})
    run(true, d);
}

} // namespace

int main(const int argc, char **argv) {
  const auto options = parseOptions(argc, argv);
  if (!options)
    return argc > 1 && std::string_view{argv[1]} == "--help" ? 0 : 2;
  std::cout << std::unitbuf;
  std::cout << "# candidates per run: " << options->candidates
            << ", timed repeats: " << options->repeats << '\n';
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
