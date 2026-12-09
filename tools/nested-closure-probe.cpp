/**
 * @file nested-closure-probe.cpp
 * @brief Cards N0 and N1 of design/projects/vortex-nested-closures.md: what a
 * held closure costs, measured before the nested change (N0) and again with
 * it (N1, which adds the nested-chain, real left-fold and cap sections).
 *
 * Three figures, none of which needs the nested change:
 *  - c, the cells one held closure occupies (image nodes, captured cells, and
 *    the cells assembling it adds to the arena);
 *  - captureClosure and assembleClosure time against nesting depth, over the
 *    legal shapes that nest today (a currying chain, a lens with a put);
 *  - the left-fold copy cost the design predicts, c * n * (n + 1) / 2 nodes,
 *    simulated by holding, for i = 1 to n, the closure whose body nests i
 *    levels: what settle would copy if each composition were its own query.
 *
 * Queries are compiled and run outside every timed region; only capture and
 * assembly are timed, each over a fresh VM so the VM-lifetime closure counter
 * (the design's open question 4) cannot refuse a repeat. Times are medians.
 */
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <stdlib.h>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using Clock = std::chrono::steady_clock;
using zigzag::CellRef;
namespace vortex = zigzag::vortex;

/// Timed repeats per figure; the probe reports the median.
constexpr std::size_t defaultRepeats = 31;
/// Repeats for each step of the fold simulation, which holds n closures.
constexpr std::size_t foldRepeats = 5;
/// Nesting depths of the capture/assemble sweep.
constexpr std::size_t depths[] = {1, 2, 4, 8, 16, 32};
/// Where the search for the deepest currying chain the compiler accepts stops.
constexpr std::size_t depthSearchCeiling = 256;
/// Fold lengths of the simulation; the compiler's AST depth budget stops a
/// currying chain near 62, so the simulation cannot go past that.
constexpr std::size_t foldLengths[] = {10, 20, 40, 60};
/// Nanoseconds per microsecond, for the printed unit.
constexpr double nsPerUs = 1000.0;
/// Depths of the real nested chain; no compiler depth budget applies, since
/// each level is its own `let`.
constexpr std::array<std::size_t, 8> nestedDepths{1, 2, 4, 8, 16, 32, 64, 128};
/// Steps of the real left fold; each step is a compile, run and settle.
constexpr std::array<std::size_t, 4> realFoldLengths{10, 20, 40, 80};
constexpr std::array<std::size_t, 5> boundFoldLengths{10, 20, 40, 80, 160};
/// Queries the cap section runs on one VM; past the default cap's 32,713
/// query refusal point of the per-VM counter.
constexpr std::size_t valueCapQueries = 40'000;

struct Session {
  zigzag::ArenaManifold arena;
  vortex::VortexCore core{arena};
  xanadu::MultiStoreCoordinator coordinator{core};
  xanadu::vql::VQLEngine engine{coordinator};

  std::optional<CellRef> run(const std::string &query) {
    vortex::VortexVM vm{core};
    xanadu::vql::QueryExecutor executor(engine, vm);
    const auto result = executor.execute(query);
    if (!result || result->size() != 1U) {
      std::cerr << "query failed (" << query.substr(0, 40) << "...): "
                << (result ? "no single result" : result.error().message)
                << '\n';
      return std::nullopt;
    }
    if (const auto retained = executor.programRetainedBecause())
      std::cerr << "retained (not held): " << *retained << '\n';
    return result->front();
  }
};

/// `\($v1) \($v2) ... \($vd) $v1`: a body that creates a closure, d deep.
std::string curryingChain(const std::size_t depth) {
  std::string text;
  for (std::size_t i = 1; i <= depth; ++i)
    text += "\\($v" + std::to_string(i) + ") ";
  return "let $f := " + text + "$v1; return $f";
}

double medianNs(std::vector<double> &samples) {
  std::ranges::sort(samples);
  return samples[samples.size() / 2];
}

struct Measured {
  std::size_t nodes{};
  std::size_t graph{};
  std::size_t captured{};
  std::size_t cellsAdded{};
  double captureNs{};
  double assembleNs{};
};

std::size_t capturedCells(const vortex::HeldClosureImage &image) {
  std::size_t total = 0;
  for (const auto root : image.roots)
    for (const auto &stream :
         std::get<vortex::HeldClosureNode>(image.nodes[root]).captures)
      total += stream.size();
  return total;
}

/// Capture then assemble @p root @p repeats times; medians and sizes.
std::optional<Measured> measure(Session &s, const CellRef root,
                                const std::size_t repeats) {
  Measured out;
  std::vector<double> capture, assemble;
  for (std::size_t i = 0; i < repeats + 1; ++i) {
    vortex::VortexVM vm{s.core};
    const auto t0    = Clock::now();
    const auto image = vortex::captureClosure(vm, root);
    const auto t1    = Clock::now();
    if (!image) {
      std::cerr << "capture refused: " << image.error().message << '\n';
      return std::nullopt;
    }
    vortex::VortexVM maker{s.core};
    const auto before = s.arena.cellCount();
    const auto t2     = Clock::now();
    const auto made   = vortex::assembleClosure(maker, *image);
    const auto t3     = Clock::now();
    if (!made) {
      std::cerr << "assemble refused: " << made.error().message << '\n';
      return std::nullopt;
    }
    if (i == 0) {
      out.nodes    = image->nodes.size();
      out.captured = capturedCells(*image);
      out.graph    = static_cast<std::size_t>(
          std::ranges::count_if(image->nodes, [](const vortex::HeldNode &node) {
            return std::holds_alternative<vortex::HeldGraphNode>(node);
          }));
      out.cellsAdded = s.arena.cellCount() - before;
      continue; // the first pass warms caches and names d.vortex.held
    }
    capture.push_back(
        std::chrono::duration<double, std::nano>(t1 - t0).count());
    assemble.push_back(
        std::chrono::duration<double, std::nano>(t3 - t2).count());
  }
  out.captureNs  = medianNs(capture);
  out.assembleNs = medianNs(assemble);
  return out;
}

void row(const std::string_view label, const Measured &m) {
  std::cout << label << '\t' << m.nodes << '\t' << m.graph << '\t' << m.captured
            << '\t' << m.cellsAdded << '\t' << m.captureNs / nsPerUs << '\t'
            << m.assembleNs / nsPerUs << '\n';
}

void header() {
  std::cout << "case\tnodes\tgraph_nodes\tcaptured\tcells_added\tcapture_"
               "us\tassemble_us\n";
}

/// A closure whose body applies a shape: the case shapecapture's HeldGraphNode
/// serves. Built by hand because VQL has no spelling that lowers to it.
std::optional<CellRef> shapeClosure(Session &s) {
  const auto shape =
      s.engine.tryExecute(R"(let $s := { +d.tag, +d.mark: "x" } return $s)");
  if (!shape || shape->size() != 1U) return std::nullopt;
  vortex::VortexVM vm{s.core};
  const auto local  = s.arena.makeCell("applied subject");
  const auto answer = s.arena.makeCell("answer");
  const auto body   = vm.mintOpcode(vortex::OpcodeKind::ApplyShape);
  s.core.bindInput(body, local);
  s.core.bindInput(body, shape->front());
  for (const std::int64_t limit : {16, 4, 8})
    s.core.bindInput(body, s.arena.makeScalarCell(limit));
  s.core.bindOutput(body, answer);
  const auto ret = vm.mintOpcode(vortex::OpcodeKind::ReturnFrame);
  if (!s.arena.link(body, s.core.dims().spin, zigzag::DimVector::POS, ret))
    return std::nullopt;
  const auto frame = vm.makeFrameDescriptor(vortex::FrameDescriptorSpec{
      .entry         = body,
      .locals        = {local, answer},
      .argumentPorts = {{local, vortex::FramePortKind::Stream}},
      .resultPorts   = {{answer, vortex::FramePortKind::Stream}}});
  if (!frame) return std::nullopt;
  s.core.bindInput(ret, *frame);
  const auto descriptor =
      vm.makeClosureDescriptor(vortex::ClosureDescriptorSpec{
          .frameDescriptor = *frame,
          .maxFormalCount  = 1,
          .frameInputs     = {{vortex::ClosureInputSource::Applied, 0}}});
  if (!descriptor) return std::nullopt;
  const auto value = vm.makeClosureValue(*descriptor, {});
  if (!value) return std::nullopt;
  const auto held = vortex::holdClosure(vm, *value);
  if (!held) return std::nullopt;
  return *held;
}

void cellsPerClosure(const std::size_t repeats) {
  std::cout << "\n## c: cells per held closure (typical VQL closures)\n";
  header();
  Session s;
  const std::pair<std::string_view, std::string_view> cases[] = {
      {"identity   \\($x) $x", R"(let $f := \($x) $x; return $f)"},
      {"increment  \\($x) $x + 1", R"(let $f := \($x) $x + 1; return $f)"},
      {"capture    \\($x) $x + $k",
       R"(let $k := 10; let $f := \($x) $x + $k; return $f)"},
      {"two formals \\($a, $b) $a + $b",
       R"(let $f := \($a, $b) $a + $b; return $f)"},
      {"triple     \\($x) $x + 1 + 2",
       R"(let $f := \($x) $x + 1 + 2; return $f)"},
      {"curry 2    \\($a) \\($b) $a + $b",
       R"(let $f := \($a) \($b) $a + $b; return $f)"},
  };
  if (const auto shaped = shapeClosure(s)) {
    if (const auto m = measure(s, *shaped, repeats))
      row("shape      \\($x) ApplyShape {+d.tag, +d.mark: \"x\"}", *m);
  }
  for (const auto &[label, query] : cases) {
    const auto root = s.run(std::string{query});
    if (!root) continue;
    if (const auto m = measure(s, *root, repeats)) row(label, *m);
  }
}

void depthSweep(const std::size_t repeats) {
  std::cout << "\n## currying chain: capture and assemble against depth\n";
  header();
  Session s;
  std::optional<Measured> first, last;
  std::size_t lastDepth = 0;
  for (const auto depth : depths) {
    const auto root = s.run(curryingChain(depth));
    if (!root) continue;
    const auto m = measure(s, *root, repeats);
    if (!m) continue;
    row("depth " + std::to_string(depth), *m);
    if (!first) first = m;
    last      = m;
    lastDepth = depth;
  }
  // The compiler's own AST depth budget refuses a deep chain before capture
  // can: find where, since that is the nesting a user can reach today.
  std::size_t deepest = lastDepth;
  for (auto d = lastDepth + 1; d <= depthSearchCeiling; ++d) {
    vortex::VortexVM vm{s.core};
    xanadu::vql::QueryExecutor executor(s.engine, vm);
    if (!executor.execute(curryingChain(d))) break;
    deepest = d;
  }
  std::cout << "deepest currying chain the compiler accepts: " << deepest
            << '\n';
  if (first && last && lastDepth > 1) {
    const double perLevel =
        (static_cast<double>(last->nodes) - static_cast<double>(first->nodes)) /
        static_cast<double>(lastDepth - 1);
    std::cout << "nodes per nesting level (slope): " << perLevel << '\n';
    if (perLevel > 0)
      std::cout << "depth at which one image reaches the node limit ("
                << vortex::defaultHeldClosureNodeLimit << "): "
                << static_cast<double>(vortex::defaultHeldClosureNodeLimit) /
                       perLevel
                << '\n';
  }
}

void lensPut(const std::size_t repeats) {
  std::cout << "\n## lens with a put (the one legal two-image shape)\n";
  header();
  Session s;
  const auto get = s.run(R"(let $f := \($x) $x; return $f)");
  const auto put = s.run(R"(let $f := \($x) $x + 1; return $f)");
  if (!get || !put) return;
  const auto dimension =
      s.core.findOrMintDimension(vortex::heldLensDimensionName);
  const auto record = s.arena.makeCell();
  if (!s.arena.link(*get, dimension, zigzag::DimVector::POS, record) ||
      !s.arena.link(record, dimension, zigzag::DimVector::POS, *put)) {
    std::cerr << "lens link refused\n";
    return;
  }
  if (const auto m = measure(s, *get, repeats)) {
    row("lens (get alone is the row's nodes)", *m);
    vortex::VortexVM vm{s.core};
    if (const auto image = vortex::captureClosure(vm, *get);
        image &&
        std::get<vortex::HeldClosureNode>(image->nodes[image->roots.front()])
            .lens)
      std::cout << "one image: " << image->nodes.size()
                << " nodes, the put callback a closure node of it\n";
  }
}

/// Holds, for i = 1 to n, the closure that nests i levels, as a left fold of
/// compositions would make settle do, and totals the nodes copied.
void foldSimulation() {
  std::cout << "\n## left-fold copy cost: sum over i = 1..n of the depth-i "
               "image\n";
  std::cout
      << "n\tnodes_copied\tpredicted n*b+c*n(n-1)/2\tcapture+assemble_ms\n";
  Session s;
  std::size_t base     = 0;
  std::size_t perLevel = 0;
  for (const auto n : foldLengths) {
    std::size_t total = 0;
    double ns         = 0;
    for (std::size_t i = 1; i <= n; ++i) {
      const auto root = s.run(curryingChain(i));
      if (!root) return;
      const auto m = measure(s, *root, foldRepeats);
      if (!m) return;
      total += m->nodes;
      ns += m->captureNs + m->assembleNs;
      if (i == 1) base = m->nodes;
      if (i == 2) perLevel = m->nodes - base;
    }
    std::cout << n << '\t' << total << '\t'
              << base * n + perLevel * n * (n - 1) / 2 << " (c=" << perLevel
              << ")\t" << ns / 1e6 << '\n';
  }
}

/// Real nested closures (N1): `$c_i := \($x) $c_{i-1}($x)`, depth levels of a
/// closure that captures a closure, held in one image.
void nestedChain(const std::size_t repeats) {
  std::cout << "\n## real nested chain: capture and assemble against depth\n";
  header();
  Session s;
  std::optional<Measured> first, last;
  std::size_t lastDepth = 0;
  for (const auto depth : nestedDepths) {
    std::string query = R"(let $c0 := \($x) $x + 1; )";
    for (std::size_t i = 1; i <= depth; ++i)
      query += "let $c" + std::to_string(i) + " := \\($x) $c" +
               std::to_string(i - 1) + "($x); ";
    query += "return $c" + std::to_string(depth);
    const auto root = s.run(query);
    if (!root) continue;
    const auto m = measure(s, *root, repeats);
    if (!m) continue;
    row("nested depth " + std::to_string(depth), *m);
    if (!first) first = m;
    last      = m;
    lastDepth = depth;
  }
  if (first && last && lastDepth > nestedDepths.front())
    std::cout << "nodes per nesting level (slope): "
              << (static_cast<double>(last->nodes) -
                  static_cast<double>(first->nodes)) /
                     static_cast<double>(lastDepth - nestedDepths.front())
              << '\n';
}

/// The real left fold: each step is a query whose result captures the previous
/// held result, so settle copies the whole chain again every step. Sums the
/// nodes each settle copied (the image of what it returned).
void realFold() {
  std::cout << "\n## real left fold: settle copies the whole chain each step\n";
  std::cout << "n\tnodes_copied\tfinal_image_nodes\tcells_added\tlast_step_"
               "cells\tseconds\n";
  for (const auto n : realFoldLengths) {
    Session s;
    auto current = s.run(R"(let $f := \($x) $x + 1; return $f)");
    if (!current) return;
    std::size_t total      = 0;
    const auto cellsBefore = s.arena.cellCount();
    std::size_t lastStep   = 0;
    const auto t0          = Clock::now();
    bool failed            = false;
    for (std::size_t i = 1; i <= n; ++i) {
      s.engine.setVariable("prev", *current);
      const auto stepBefore = s.arena.cellCount();
      current               = s.run(R"(let $g := \($x) $prev($x); return $g)");
      lastStep              = s.arena.cellCount() - stepBefore;
      if (!current) {
        failed = true;
        break;
      }
      vortex::VortexVM vm{s.core};
      if (const auto image = vortex::captureClosure(vm, *current))
        total += image->nodes.size();
    }
    if (failed) return;
    vortex::VortexVM vm{s.core};
    const auto image = vortex::captureClosure(vm, *current);
    std::cout << n << '\t' << total << '\t' << (image ? image->nodes.size() : 0)
              << '\t' << s.arena.cellCount() - cellsBefore << '\t' << lastStep
              << '\t'
              << std::chrono::duration<double>(Clock::now() - t0).count()
              << '\n';
  }
}

/// The left fold with every intermediate bound in one program: settle holds
/// every bound closure and the result. Reports the cells the settle leaves
/// and the time of the whole query (compile, run and settle). Linear when the
/// roots are captured jointly (N2), quadratic when each root copies the chain
/// below it.
void boundFold() {
  std::cout << "\n## bound left fold: every intermediate bound, one settle\n";
  std::cout << "n\tcells_left\tseconds\n";
  for (const auto n : boundFoldLengths) {
    Session s;
    std::string query = R"(let $c0 := \($x) $x + 1; )";
    for (std::size_t i = 1; i <= n; ++i)
      query += "let $c" + std::to_string(i) + " := \\($x) $c" +
               std::to_string(i - 1) + "($x); ";
    query += "return $c" + std::to_string(n);
    const auto before = s.arena.cellCount();
    const auto t0     = Clock::now();
    if (!s.run(query)) return;
    const auto seconds =
        std::chrono::duration<double>(Clock::now() - t0).count();
    std::cout << n << '\t' << s.arena.cellCount() - before << '\t' << seconds
              << '\n';
  }
}

/// A5: the closure-creation cap bounds a program, so one VM across many
/// programs is never refused (before, it was refused at query 32,713).
void valueCap() {
  std::cout << "\n## closure-creation cap (default "
            << vortex::LogicalClosureLimits{}.maxValuesCreated
            << "), per program\n";
  Session s;
  vortex::VortexVM vm{s.core};
  const auto t0     = Clock::now();
  std::size_t count = 0;
  std::string refusal;
  for (; count < valueCapQueries; ++count) {
    xanadu::vql::QueryExecutor executor(s.engine, vm);
    const auto made = executor.execute(R"(let $f := \($x) $x; return $f)");
    if (!made) {
      refusal = made.error().message;
      break;
    }
  }
  std::cout << "one VM across " << count << " queries: "
            << (refusal.empty() ? "never refused" : "refused: " + refusal)
            << ", " << std::chrono::duration<double>(Clock::now() - t0).count()
            << " s\n";
}

} // namespace

int main(const int argc, char **argv) {
  std::size_t repeats = defaultRepeats;
  bool foldToo        = true;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg{argv[i]};
    if (arg == "--repeats" && i + 1 < argc) {
      std::from_chars(argv[i + 1],
                      argv[i + 1] + std::string_view{argv[i + 1]}.size(),
                      repeats);
      ++i;
    } else if (arg == "--no-fold") {
      foldToo = false;
    } else {
      std::cout << "Usage: nested-closure-probe [--repeats R] [--no-fold]\n";
      return arg == "--help" ? 0 : 2;
    }
  }
  std::array<double, 3> load{};
  const auto printLoad = [&](const char *when) {
    if (getloadavg(load.data(), 3) == 3)
      std::cout << "# load average " << when << ": " << load[0] << ' '
                << load[1] << ' ' << load[2] << '\n';
  };
  std::cout << std::unitbuf;
  std::cout << "# repeats per figure: " << repeats << " (median)\n";
  printLoad("before");
  try {
    cellsPerClosure(repeats);
    depthSweep(repeats);
    lensPut(repeats);
    nestedChain(repeats);
    if (foldToo) foldSimulation();
    if (foldToo) realFold();
    if (foldToo) boundFold();
    if (foldToo) valueCap();
  } catch (const std::exception &error) {
    std::cerr << "probe failed: " << error.what() << '\n';
    return 1;
  }
  printLoad("after");
  return 0;
}
