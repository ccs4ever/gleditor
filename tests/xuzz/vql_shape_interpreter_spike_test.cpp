// SPIKE S1 (throwaway, design/projects/vql-shape-dispatch-design.md §7.5): the
// (a) interpreter, a Vortex graph assembled over existing opcodes only, that
// answers "does this candidate hold this shape handle's rules" by reading the
// rule rank, compared with the C++ ShapeHolds fold (opcode 101) on the same
// cells. It builds nothing for production: the graph is assembled here by a
// test-local assembler, in the way `compile_view_steps.cpp` assembles the view
// fold, and the measurement is DISABLED_Measure.
//
// Run: xuzz_test --gtest_also_run_disabled_tests --gtest_filter='*S1Spike*'
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/shape_cells.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

constexpr std::int64_t forwardSign  = 1;
constexpr std::int64_t backwardSign = -1;

/// A straight-line assembler over the VM's public API, as the VQL compiler's
/// emitOp / appendOpcode / emitInput / emitOutput are.
class Asm {
public:
  Asm(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
      zigzag::vortex::VortexVM &vm)
      : arena_(arena), core_(core), vm_(vm) {}

  CellRef constant(const CellValue &value) {
    const CellRef c = arena_.makeCell();
    core_.writeValue(c, 0, std::nullopt, value);
    return c;
  }
  /// A slot the body writes. In a frame body it is one of the frame's locals.
  CellRef slot() {
    const CellRef c = arena_.makeCell();
    locals.push_back(c);
    return c;
  }
  CellRef append(const CellRef op) {
    if (tail_)
      zigzag::expectWritten(arena_.link(*tail_, core_.dims().spin, false, op));
    else
      entry = op;
    tail_ = op;
    return op;
  }
  CellRef emit(const OpcodeKind kind) { return append(vm_.mintOpcode(kind)); }
  CellRef label() { return vm_.mintOpcode(OpcodeKind::Nop); }
  void place(const CellRef l) { append(l); }
  void in(const CellRef op, const CellRef c) { core_.bindInput(op, c); }
  void out(const CellRef op, const CellRef c) { core_.bindOutput(op, c); }

  CellRef binary(const OpcodeKind kind, const CellRef l, const CellRef r) {
    const auto op = emit(kind);
    in(op, l);
    in(op, r);
    const auto result = slot();
    out(op, result);
    return result;
  }
  CellRef notOf(const CellRef v) {
    const auto op = emit(OpcodeKind::Not);
    in(op, v);
    const auto result = slot();
    out(op, result);
    return result;
  }
  void copy(const CellRef from, const CellRef to) {
    const auto op = emit(OpcodeKind::CopyCellRefs);
    in(op, from);
    out(op, to);
  }
  void branchFalse(const CellRef cond, const CellRef target) {
    const auto op = emit(OpcodeKind::BranchFalseCell);
    in(op, cond);
    in(op, target);
  }
  void jump(const CellRef target) {
    const auto op = emit(OpcodeKind::BranchFalseCell);
    in(op, constant(CellValue(false)));
    in(op, target);
  }
  void require(const CellRef cond, const std::string &message) {
    const auto op = emit(OpcodeKind::Assert);
    in(op, cond);
    in(op, constant(CellValue(message)));
  }
  CellRef linkRead(const CellRef from, const zigzag::DimRef dimension) {
    const auto op = emit(OpcodeKind::Link);
    in(op, from);
    in(op, constant(CellValue(static_cast<std::int64_t>(dimension))));
    in(op, constant(CellValue(forwardSign)));
    const auto result = slot();
    out(op, result);
    return result;
  }
  CellRef presence(const CellRef value) {
    const auto begin = emit(OpcodeKind::StreamBegin);
    in(begin, value);
    const auto iterator = slot();
    out(begin, iterator);
    const auto next = emit(OpcodeKind::IteratorNext);
    in(next, iterator);
    const auto item    = slot();
    const auto present = slot();
    out(next, item);
    out(next, present);
    return present;
  }
  CellRef probe(const CellRef anchor, const CellRef dimension,
                const CellRef sign) {
    const auto op = emit(OpcodeKind::ProbeLink);
    in(op, anchor);
    in(op, dimension);
    in(op, sign);
    const auto result = slot();
    out(op, result);
    return result;
  }

  std::optional<CellRef> entry;
  std::vector<CellRef> locals;
  std::vector<CellRef> descriptorUsers; ///< ops that name the frame

private:
  zigzag::ArenaManifold &arena_;
  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;
  std::optional<CellRef> tail_;
};

struct S1SpikeTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  VQLEngine engine{core};
  ShapeLimits limits;

  [[nodiscard]] ShapeDimensions dims() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }

  CellRef handleOf(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_TRUE(result.has_value()) << query.substr(0, 120) << ": "
                                    << (result ? "" : result.error().message);
    if (!result || result->size() != 1) return zigzag::noCell;
    return result->front();
  }

  struct Answer {
    bool success{};
    std::string message;
    std::optional<bool> holds;
  };

  // -- the C++ fold: one ShapeHolds opcode, as the compiler emits it.
  struct Prepared {
    CellRef cursor{};
    CellRef out{};
  };
  Prepared prepareHolds(const CellRef candidate, const CellRef handle) {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(OpcodeKind::ShapeHolds);
    core.bindInput(op, candidate);
    core.bindInput(op, arena.makeScalarCell(static_cast<std::int64_t>(handle)));
    core.bindInput(
        op, arena.makeScalarCell(static_cast<std::int64_t>(limits.maxRules)));
    core.bindInput(
        op, arena.makeScalarCell(static_cast<std::int64_t>(limits.maxDepth)));
    core.bindInput(op, arena.makeScalarCell(
                           static_cast<std::int64_t>(limits.maxPathSteps)));
    core.bindOutput(op, out);
    return {vm.spawnCursor(op), out};
  }

  // -- the interpreter: one frame, recursive through InvokeFrame for a nested
  // target. It reads cells and uses only opcodes that existed before P1.
  struct Interpreter {
    CellRef descriptor{};
    CellRef rulesRead{};
    CellRef depth{};
  };

  Interpreter buildInterpreter() {
    const ShapeDimensions d = dims();
    Interpreter res;
    res.rulesRead = arena.makeScalarCell(std::int64_t{0});
    res.depth     = arena.makeScalarCell(std::int64_t{0});
    Asm a{arena, core, vm};
    const auto reserved = vm.reserveFrameDescriptor();
    EXPECT_TRUE(reserved.has_value());
    if (!reserved) return res;
    const CellRef one      = a.constant(CellValue(forwardSign));
    const CellRef minusOne = a.constant(CellValue(backwardSign));
    const CellRef trueC    = a.constant(CellValue(true));
    const CellRef falseC   = a.constant(CellValue(false));
    const CellRef noCellC =
        a.constant(CellValue(static_cast<std::int64_t>(zigzag::noCell)));
    const CellRef maxRules =
        a.constant(CellValue(static_cast<std::int64_t>(limits.maxRules)));
    const CellRef maxDepth =
        a.constant(CellValue(static_cast<std::int64_t>(limits.maxDepth)));
    const CellRef equalSel = a.constant(CellValue(
        static_cast<std::int64_t>(zigzag::vortex::VqlComparisonKind::Equal)));
    const auto compareEq   = [&](const CellRef l, const CellRef r) {
      const auto op = a.emit(OpcodeKind::VqlCompare);
      a.in(op, equalSel);
      a.in(op, l);
      a.in(op, r);
      const auto result = a.slot();
      a.out(op, result);
      return result;
    };
    const auto text = [&](const std::string_view v) {
      return a.constant(CellValue(std::string{v}));
    };
    const auto bumpShared = [&](const CellRef counter, const OpcodeKind kind) {
      const auto op = a.emit(kind);
      a.in(op, counter);
      a.in(op, one);
      a.out(op, counter);
    };

    const CellRef candidate = a.slot();
    const CellRef shape     = a.slot();
    const CellRef result    = a.slot();

    bumpShared(res.depth, OpcodeKind::Add);
    a.require(a.binary(OpcodeKind::Lte, res.depth, maxDepth),
              "VQL shape value exceeds maximum nesting depth");
    {
      const auto recorded = a.linkRead(shape, d.epoch);
      const auto op       = a.emit(OpcodeKind::EpochOfCell);
      a.in(op, shape);
      const auto current = a.slot();
      a.out(op, current);
      a.require(a.binary(OpcodeKind::Eq, recorded, current),
                "VQL a shape handle's cell was released and its number reused");
    }
    a.copy(trueC, result);
    const auto rules = a.emit(OpcodeKind::RankBegin);
    a.in(rules, shape);
    a.in(rules, a.constant(CellValue(static_cast<std::int64_t>(d.rule))));
    a.in(rules, one);
    const auto iterator = a.slot();
    a.out(rules, iterator);

    const CellRef failL = a.label();
    const CellRef doneL = a.label();
    const CellRef endL  = a.label();
    const auto next     = a.emit(OpcodeKind::IteratorNext);
    a.in(next, iterator);
    const auto rule    = a.slot();
    const auto present = a.slot();
    a.out(next, rule);
    a.out(next, present);
    a.branchFalse(present, endL);

    bumpShared(res.rulesRead, OpcodeKind::Add);
    a.require(a.binary(OpcodeKind::Lte, res.rulesRead, maxRules),
              "VQL shape value exceeds maximum size of rules");
    const auto kind   = a.linkRead(rule, d.kind);
    const auto isDim  = compareEq(kind, text(shapeKindDim));
    const auto isNest = compareEq(kind, text(shapeKindNested));
    a.require(a.binary(OpcodeKind::Or, isDim, isNest),
              "VQL a shape rule is a wildcard, pivot or computed rule: no "
              "predicate reading exists for it");
    {
      const auto late = a.linkRead(rule, d.late);
      const auto same = a.emit(OpcodeKind::SameCell);
      a.in(same, late);
      a.in(same, rule);
      const auto isLate = a.slot();
      a.out(same, isLate);
      a.require(a.notOf(isLate), "VQL shape rule is late (d.vql.late)");
    }
    const auto dimNumber = a.slot();
    {
      const auto op = a.emit(OpcodeKind::DimByName);
      a.in(op, rule);
      a.in(op, falseC);
      a.out(op, dimNumber);
    }
    a.require(a.notOf(compareEq(dimNumber, noCellC)),
              "VQL shape rule names a dimension the core does not know");
    const auto negated = a.linkRead(rule, d.neg);
    const auto bidir   = a.linkRead(rule, d.bidir);
    const auto dir     = a.linkRead(rule, d.dir);
    const auto posN    = a.probe(candidate, dimNumber, one);
    const auto negN    = a.probe(candidate, dimNumber, minusOne);
    const auto posP    = a.presence(posN);
    const auto negP    = a.presence(negN);

    const CellRef ruleOk  = a.slot();
    const CellRef decideL = a.label();
    const CellRef notNegL = a.label();
    a.branchFalse(negated, notNegL);
    {
      // Absence on both signs, whatever the target says.
      a.copy(a.notOf(a.binary(OpcodeKind::Or, posP, negP)), ruleOk);
      a.jump(decideL);
    }
    a.place(notNegL);
    const auto matchOne = [&](const CellRef neighbour, const CellRef there) {
      const CellRef answer  = a.slot();
      const CellRef done    = a.label();
      const CellRef tryNest = a.label();
      const CellRef bare    = a.label();
      a.copy(falseC, answer);
      a.branchFalse(there, done);
      {
        const auto voided = a.linkRead(rule, d.voided);
        const auto same   = a.emit(OpcodeKind::SameCell);
        a.in(same, voided);
        a.in(same, rule);
        const auto isVoid = a.slot();
        a.out(same, isVoid);
        a.branchFalse(a.notOf(isVoid), done);
      }
      const auto target = a.linkRead(rule, d.target);
      a.branchFalse(a.presence(target), tryNest);
      a.copy(compareEq(neighbour, target), answer);
      a.jump(done);
      a.place(tryNest);
      const auto nested = a.linkRead(rule, d.nested);
      a.branchFalse(a.presence(nested), bare);
      {
        const auto call = a.emit(OpcodeKind::InvokeFrame);
        a.in(call, *reserved);
        a.in(call, neighbour);
        a.in(call, nested);
        const auto sub = a.slot();
        a.out(call, sub);
        a.copy(sub, answer);
      }
      a.jump(done);
      a.place(bare);
      a.copy(trueC, answer);
      a.place(done);
      return answer;
    };
    const auto posOk  = matchOne(posN, posP);
    const auto negOk  = matchOne(negN, negP);
    const auto actPos = a.binary(OpcodeKind::Or, bidir, compareEq(dir, one));
    const auto actNeg =
        a.binary(OpcodeKind::Or, bidir, compareEq(dir, minusOne));
    a.copy(a.binary(OpcodeKind::Or, a.binary(OpcodeKind::And, actPos, posOk),
                    a.binary(OpcodeKind::And, actNeg, negOk)),
           ruleOk);
    a.place(decideL);
    a.branchFalse(ruleOk, failL);
    {
      const auto repeat = a.emit(OpcodeKind::BranchFalseCell);
      a.in(repeat, falseC);
      a.in(repeat, next);
    }
    a.place(endL);
    a.jump(doneL);
    a.place(failL);
    a.copy(falseC, result);
    a.place(doneL);
    bumpShared(res.depth, OpcodeKind::Sub);
    const auto ret = a.emit(OpcodeKind::ReturnFrame);
    a.in(ret, *reserved);

    const auto made = vm.finalizeFrameDescriptor(
        *reserved, zigzag::vortex::FrameDescriptorSpec{
                       .entry         = a.entry,
                       .locals        = a.locals,
                       .argumentPorts = {candidate, shape},
                       .resultPorts   = {result},
                   });
    EXPECT_TRUE(made.has_value()) << (made ? "" : made.error().message);
    res.descriptor = *reserved;
    return res;
  }

  /// The whole program for one (candidate, handle): handle number to cell,
  /// then the frame.
  struct Program {
    CellRef entry{};
    CellRef out{};
  };
  Program programFor(const Interpreter &interp, const CellRef candidate,
                     const CellRef handle) {
    Asm m{arena, core, vm};
    const auto box = m.constant(CellValue(static_cast<std::int64_t>(handle)));
    const auto cellOf = m.emit(OpcodeKind::CellOfInt);
    m.in(cellOf, box);
    const auto shapeRef = m.slot();
    m.out(cellOf, shapeRef);
    // The nest-wide counters are shared cells, so each call starts them at
    // zero: two more ops a production interpreter pays at its entry too.
    const auto zero = m.constant(CellValue(std::int64_t{0}));
    for (const CellRef counter : {interp.rulesRead, interp.depth}) {
      const auto reset = m.emit(OpcodeKind::Add);
      m.in(reset, zero);
      m.in(reset, zero);
      m.out(reset, counter);
    }
    const auto call = m.emit(OpcodeKind::InvokeFrame);
    m.in(call, interp.descriptor);
    m.in(call, candidate);
    m.in(call, shapeRef);
    const auto out = arena.makeCell();
    m.out(call, out);
    m.emit(OpcodeKind::Halt);
    return {*m.entry, out};
  }

  struct Run {
    bool success{};
    std::string message;
    std::optional<bool> holds;
    std::size_t ops{};
    std::size_t cells{};
  };
  Run runOnce(const Program &p) {
    Run r;
    const auto before             = arena.cellCount();
    const auto cursor             = vm.spawnCursor(p.entry);
    r.success                     = true;
    constexpr std::size_t stepCap = 2'000'000;
    std::vector<int> trace;
    while (const auto at = vm.getCursorOpcode(cursor)) {
      if (r.ops >= stepCap) {
        r.success = false;
        r.message = "step cap; last ops:";
        for (std::size_t i = trace.size() > 40 ? trace.size() - 40 : 0;
             i < trace.size(); ++i)
          r.message += " " + std::to_string(trace[i]);
        break;
      }
      if (vm.getOpcodeKind(*at) == OpcodeKind::Halt) break;
      if (r.ops >= stepCap - 40)
        trace.push_back(
            static_cast<int>(vm.getOpcodeKind(*at).value_or(OpcodeKind::Nop)));
      const auto step = vm.step(cursor);
      ++r.ops;
      if (!step.success) {
        r.success = false;
        r.message = step.errorMessage;
        if (step.failingClause)
          r.message += " [op " +
                       std::to_string(static_cast<int>(
                           vm.getOpcodeKind(*step.failingClause)
                               .value_or(OpcodeKind::Nop))) +
                       " cell " + std::to_string(*step.failingClause) + "]";
        break;
      }
    }
    if (r.success)
      if (const auto cell = vm.resultCell(cursor, p.out))
        if (const auto v = core.render(*cell))
          if (const auto *flag = std::get_if<bool>(&*v)) r.holds = *flag;
    r.cells = arena.cellCount() - before;
    return r;
  }
  [[nodiscard]] static std::size_t unlimited() {
    return std::numeric_limits<std::size_t>::max() / 2;
  }
  /// Fuel: the least work budget under which the program still succeeds.
  std::size_t fuelOf(const Program &p) {
    std::size_t lo = 0, hi = 1u << 24;
    const auto fits = [&](const std::size_t work) {
      arena.setExecutionLimits(arena.allocationLimit(), work, unlimited());
      const auto cursor = vm.spawnCursor(p.entry);
      const auto result = vm.run(cursor, 100'000'000);
      // A refused run leaves its cursor at the failing op, which the VM counts
      // as an active stream cursor; clear it so the next probe can run.
      if (!result.success) vm.setCursorOpcode(cursor, std::nullopt);
      return result.success;
    };
    while (lo < hi) {
      const auto mid = lo + (hi - lo) / 2;
      if (fits(mid))
        hi = mid;
      else
        lo = mid + 1;
    }
    arena.setExecutionLimits(arena.allocationLimit(), unlimited(), unlimited());
    return lo;
  }
  void refusalCase(const char *label, const std::string &query, bool late);
  Program holdsProgram(const CellRef candidate, const CellRef handle) {
    const auto p = prepareHolds(candidate, handle);
    // spawnCursor's entry is the opcode; recover it.
    return {*vm.getCursorOpcode(p.cursor), p.out};
  }

  // -- corpus
  CellRef value() {
    if (!valueCell) valueCell = arena.makeCell("v");
    return *valueCell;
  }
  std::optional<CellRef> valueCell;
  struct Case {
    std::string name;
    CellRef handle{};
    CellRef holdsCandidate{};
    CellRef failsCandidate{};
    std::size_t rules{};
  };
  Case flat(const std::size_t n, const bool withTarget,
            const std::size_t dimCount = 0) {
    Case c{.name = std::string{withTarget ? "flat-target-" : "flat-presence-"} +
                   std::to_string(n) + (dimCount ? "-dims8" : ""),
           .rules = n};
    const std::size_t distinct = dimCount ? dimCount : n;
    std::string text           = "let $s := { ";
    c.holdsCandidate           = arena.makeCell("ok");
    c.failsCandidate           = arena.makeCell("bad");
    const std::string prefix   = c.name + ".k";
    for (std::size_t i = 0; i < n; ++i) {
      const auto which = i % distinct;
      const auto dim =
          engine.resolveDimension("d." + prefix + std::to_string(which));
      if (i) text += ", ";
      text += "+d." + prefix + std::to_string(which);
      if (withTarget) text += ": \"v\"";
      if (i < distinct) {
        const auto leaf = arena.makeCell("v");
        EXPECT_TRUE(arena.link(c.holdsCandidate, dim, DimVector::POS, leaf));
        // the failing candidate lacks the last distinct dimension
        if (which + 1 < distinct)
          EXPECT_TRUE(arena.link(c.failsCandidate, dim, DimVector::POS,
                                 arena.makeCell("v")));
      }
    }
    text += " } return $s";
    c.handle = handleOf(text);
    return c;
  }
  Case nested(const std::size_t m) {
    Case c{.name = "nested-" + std::to_string(m), .rules = m + 1};
    const auto n     = engine.resolveDimension("d." + c.name + ".n");
    const auto leaf  = engine.resolveDimension("d." + c.name + ".leaf");
    std::string text = "let $s := ";
    for (std::size_t i = 0; i < m; ++i) text += "{ +d." + c.name + ".n: ";
    text += "{ +d." + c.name + ".leaf }";
    for (std::size_t i = 0; i < m; ++i) text += " }";
    text += " return $s";
    const auto chain = [&](const bool full) {
      CellRef top     = arena.makeCell("c0");
      CellRef current = top;
      for (std::size_t i = 0; i < m; ++i) {
        const auto nextCell = arena.makeCell("c");
        EXPECT_TRUE(arena.link(current, n, DimVector::POS, nextCell));
        current = nextCell;
      }
      if (full)
        EXPECT_TRUE(
            arena.link(current, leaf, DimVector::POS, arena.makeCell("v")));
      return top;
    };
    c.holdsCandidate = chain(true);
    c.failsCandidate = chain(false);
    c.handle         = handleOf(text);
    return c;
  }
};

TEST_F(S1SpikeTest, TheInterpreterAgreesWithShapeHoldsOnTheCorpus) {
  const auto interp = buildInterpreter();
  ASSERT_NE(interp.descriptor, zigzag::noCell);
  for (const Case &c : {flat(1, false), flat(8, true), nested(1), nested(8)}) {
    ASSERT_NE(c.handle, zigzag::noCell) << c.name;
    for (const CellRef cand : {c.holdsCandidate, c.failsCandidate}) {
      const auto want = runOnce(holdsProgram(cand, c.handle));
      const auto got  = runOnce(programFor(interp, cand, c.handle));
      ASSERT_TRUE(want.success) << c.name << want.message;
      ASSERT_TRUE(got.success) << c.name << ": " << got.message;
      EXPECT_EQ(got.holds, want.holds) << c.name;
    }
  }
}

void S1SpikeTest::refusalCase(const char *label, const std::string &query,
                              const bool late) {
  const auto interp = buildInterpreter();
  engine.setVariable(
      "items", std::vector<CellRef>{arena.makeCell("a"), arena.makeCell("b")});
  const auto cand = arena.makeCell("x");
  const auto dim  = engine.resolveDimension("d.tag");
  EXPECT_TRUE(arena.link(cand, dim, DimVector::POS, arena.makeCell("red")));
  CellRef handle = zigzag::noCell;
  if (late) {
    const auto made = engine.tryExecute(query);
    ASSERT_TRUE(made.has_value());
    handle = made->front();
  } else {
    handle = handleOf(query);
  }
  if (handle == zigzag::noCell) {
    std::cout << "S1 refusal " << label << ": did not mint\n";
    return;
  }
  const auto text = [](const Run &r) {
    return r.success ? std::string{r.holds && *r.holds ? "true" : "false"}
                     : r.message;
  };
  const auto cpp = runOnce(holdsProgram(cand, handle));
  const auto vtx = runOnce(programFor(interp, cand, handle));
  std::cout << "S1 refusal " << label << " | ShapeHolds: " << text(cpp)
            << " | interpreter: " << text(vtx) << "\n";
}

TEST_F(S1SpikeTest, RefusalWildcard) {
  refusalCase("wildcard", "let $s := { *, +d.tag } return $s", false);
}
TEST_F(S1SpikeTest, RefusalExact) {
  refusalCase("exact {}", "let $s := {} return $s", false);
}
TEST_F(S1SpikeTest, RefusalPivot) {
  refusalCase("pivot", "let $s := { d.1 <=> d.priority } return $s", false);
}
TEST_F(S1SpikeTest, RefusalComputed) {
  refusalCase("computed", "let $s := { +d.a := ./value() } return $s", false);
}
TEST_F(S1SpikeTest, RefusalLate) {
  refusalCase("late", "for $i in $items let $s := { +d.tag: $i } return $s",
              true);
}

TEST_F(S1SpikeTest, DISABLED_DepthProbe) {
  for (const std::size_t m : {8u, 16u, 24u, 32u, 48u, 64u}) {
    std::string text = "let $s := ";
    for (std::size_t i = 0; i < m; ++i) text += "{ +d.n: ";
    text += "{ +d.leaf }";
    for (std::size_t i = 0; i < m; ++i) text += " }";
    text += " return $s";
    const auto r = engine.tryExecute(text);
    std::cout << "S1 depth " << m << ": "
              << (r ? "mints" : r.error().message.substr(0, 90)) << "\n";
  }
}

TEST_F(S1SpikeTest, DISABLED_FrameCeiling) {
  // How many interpreter calls one VM serves before InvokeFrame refuses, and
  // what a call leaves in the arena.
  const auto interp = buildInterpreter();
  const auto c      = flat(1, false);
  const auto before = arena.cellCount();
  std::size_t calls = 0;
  std::string why;
  for (; calls < 100'000; ++calls) {
    const auto r = runOnce(programFor(interp, c.holdsCandidate, c.handle));
    if (!r.success) {
      why = r.message;
      break;
    }
  }
  std::cout << "S1 frame ceiling: " << calls << " calls, "
            << (arena.cellCount() - before) << " cells added, then: " << why
            << std::endl;
}

TEST_F(S1SpikeTest, DISABLED_Measure) {
  using Clock       = std::chrono::steady_clock;
  const auto interp = buildInterpreter();
  // One case per process: the dimension table, which both folds search by
  // name, grows with every case built, so a shared arena would price each case
  // by the ones built before it. S1_CASE is "presence|target,N[,DIMS]" or
  // "nested,M".
  std::vector<Case> corpus;
  const char *spec = std::getenv("S1_CASE");
  ASSERT_NE(spec, nullptr) << "set S1_CASE";
  std::vector<std::size_t> number;
  std::string kind;
  {
    std::string rest{spec};
    kind = rest.substr(0, rest.find(','));
    for (std::size_t at = rest.find(','); at != std::string::npos;
         at             = rest.find(',', at + 1))
      number.push_back(std::stoul(rest.substr(at + 1)));
  }
  if (kind == "nested")
    corpus.push_back(nested(number.at(0)));
  else
    corpus.push_back(flat(number.at(0), kind == "target",
                          number.size() > 1 ? number[1] : 0));
  std::cout << "S1 case,which,candidate,ops,fuel,cells,us_per_call"
            << std::endl;
  for (const Case &c : corpus) {
    ASSERT_NE(c.handle, zigzag::noCell) << c.name;
    for (const auto &[label, cand] : {std::pair{"holds", c.holdsCandidate},
                                      std::pair{"fails", c.failsCandidate}}) {
      for (const bool interpreted : {false, true}) {
        const auto program = interpreted ? programFor(interp, cand, c.handle)
                                         : holdsProgram(cand, c.handle);
        const auto first   = runOnce(program);
        if (!first.success) {
          std::cout << "S1 " << c.name << ","
                    << (interpreted ? "vortex" : "cpp") << "," << label
                    << ",REFUSED: " << first.message << "\n";
          continue;
        }
        const auto fuel        = fuelOf(program);
        const std::size_t reps = c.rules > 512 ? 20 : 200;
        const auto begin       = Clock::now();
        for (std::size_t i = 0; i < reps; ++i) {
          const auto cursor = vm.spawnCursor(program.entry);
          const auto r      = vm.run(cursor, 100'000'000);
          ASSERT_TRUE(r.success) << r.errorMessage;
        }
        const auto us =
            std::chrono::duration<double, std::micro>(Clock::now() - begin)
                .count() /
            static_cast<double>(reps);
        std::cout << "S1 " << c.name << "," << (interpreted ? "vortex" : "cpp")
                  << "," << label << "," << first.ops << "," << fuel << ","
                  << first.cells << "," << us << "\n";
      }
    }
  }
}

} // namespace
