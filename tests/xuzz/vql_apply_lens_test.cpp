/**
 * @file vql_apply_lens_test.cpp
 * @brief V6 item 3: ApplyLens (opcode 104) applies a held lens at run time.
 * The static path (a lens the compiler holds as syntax) and the opcode path
 * are run against each other over a corpus; a held lens is used across
 * queries and after a reclaim renumbers it; each lifted refusal works and each
 * kept one still refuses by name; a stale lens refuses by name; the cycles are
 * the callback's plus the lookup; the table row refuses the mesh and export.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {
namespace {

namespace mesh = zigzag::vortex::mesh;

TEST(ApplyLensRowTest, TheRowIsOpcode104InTheClosureFamilyAndRefusesTheMesh) {
  EXPECT_EQ(static_cast<int>(OpcodeKind::ApplyLens), 104);
  const auto &row = opcodeInfo(OpcodeKind::ApplyLens);
  EXPECT_EQ(row.name, "APPLY_LENS");
  EXPECT_EQ(row.identifier, "ApplyLens");
  EXPECT_EQ(row.family, Family::Closure);
  EXPECT_TRUE(row.in.accepts(2));
  EXPECT_TRUE(row.in.accepts(3));
  EXPECT_FALSE(row.in.accepts(1));
  EXPECT_TRUE(row.out.accepts(1));
  EXPECT_FALSE(row.out.accepts(2));
  EXPECT_FALSE(row.meshRunnable);
  ASSERT_TRUE(row.meshRefusal);
  EXPECT_NE(row.meshRefusal->find("ApplyLens"), std::string_view::npos);
  EXPECT_TRUE(row.exportable());
  EXPECT_TRUE(row.rawCallRefusal);
  EXPECT_EQ(opcodeInfoNamed("APPLY_LENS")->kind, OpcodeKind::ApplyLens);
  // Later opcodes were appended after it, so it is no longer the last opcode.
  EXPECT_EQ(static_cast<int>(OpcodeKind::ApplyLens), 104);
  EXPECT_EQ(lastOpcode, OpcodeKind::FreshnessOfCell);
}

TEST(ApplyLensRowTest, TheMeshRefusesASealedProgramThatAppliesOne) {
  const mesh::VortexProgram program{
      .cells        = {{}, {}, {}, {}, {}},
      .instructions = {{0, OpcodeKind::ApplyLens, {2, 3}, {4}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{4, false}}};
  const auto sealed = mesh::sealVortexProgram(program);
  ASSERT_FALSE(sealed);
  EXPECT_EQ(sealed.error(),
            std::string{*opcodeInfo(OpcodeKind::ApplyLens).meshRefusal});
}

/// A get closure over one captured cell and its VM-level application, with
/// and without the lens record, to read what ApplyLens charges.
struct LensHarness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  CellRef op(const OpcodeKind kind) { return vm.mintOpcode(kind); }

  CellRef cursor(const CellRef start) {
    const auto halt = op(OpcodeKind::Halt);
    auto tail       = start;
    while (const auto following =
               arena.linked(tail, core.dims().spin, DimVector::POS))
      tail = *following;
    EXPECT_TRUE(arena.link(tail, core.dims().spin, DimVector::POS, halt));
    return vm.spawnCursor(start, "apply_lens_test");
  }

  /// A closure that answers its applied stream.
  CellRef echoClosure() {
    const auto applied = arena.makeCell("applied");
    const auto ret     = op(OpcodeKind::ReturnFrame);
    const auto frame   = vm.makeFrameDescriptor(FrameDescriptorSpec{
          .entry         = ret,
          .locals        = {applied},
          .argumentPorts = {{applied, FramePortKind::Stream}},
          .resultPorts   = {{applied, FramePortKind::Stream}},
    });
    EXPECT_TRUE(frame);
    core.bindInput(ret, *frame);
    const auto descriptor = vm.makeClosureDescriptor(ClosureDescriptorSpec{
        .frameDescriptor = *frame,
        .maxFormalCount  = 1,
        .frameInputs     = {{ClosureInputSource::Applied, 0}},
    });
    EXPECT_TRUE(descriptor);
    const auto value = vm.makeClosureValue(*descriptor, {});
    EXPECT_TRUE(value);
    return *value;
  }

  CellRef makeLens(const CellRef get, const std::optional<CellRef> put) {
    const auto dimension = core.findOrMintDimension(heldLensDimensionName);
    const auto record    = arena.makeCell();
    EXPECT_TRUE(arena.link(get, dimension, DimVector::POS, record));
    if (put) EXPECT_TRUE(arena.link(record, dimension, DimVector::POS, *put));
    return get;
  }

  struct Run {
    ExecutionResult result;
    std::size_t cycles{};
    std::string answer;
  };

  Run viaClosure(const CellRef closure, const std::string_view text,
                 const std::optional<std::size_t> budget = std::nullopt) {
    const auto subject = arena.makeCell(text);
    const auto apply   = op(OpcodeKind::ApplyClosure);
    core.bindInput(apply, closure);
    core.bindInput(apply, arena.makeScalarCell(static_cast<std::int64_t>(
                              ClosureCallMode::Explicit)));
    core.bindInput(apply, arena.makeCell("context"));
    core.bindInput(apply, arena.makeScalarCell(std::int64_t{1}));
    core.bindInput(apply, arena.makeCell(""));
    core.bindInput(apply, subject);
    const auto out = arena.makeCell("out");
    core.bindOutput(apply, out);
    return finish(apply, out, budget);
  }

  Run viaLens(const CellRef lens, const std::string_view text,
              const std::optional<std::size_t> budget = std::nullopt) {
    const auto subject = arena.makeCell(text);
    const auto apply   = op(OpcodeKind::ApplyLens);
    core.bindInput(apply, lens);
    core.bindInput(apply, subject);
    const auto out = arena.makeCell("out");
    core.bindOutput(apply, out);
    return finish(apply, out, budget);
  }

  Run finish(const CellRef apply, const CellRef out,
             const std::optional<std::size_t> budget) {
    const auto cur    = cursor(apply);
    const auto before = vm.totalCycles();
    auto result       = vm.run(cur, budget.value_or(1000));
    Run run{.result = result, .cycles = vm.totalCycles() - before};
    const auto cells = vm.resultCells(cur, out);
    if (result.success && cells.size() == 1)
      run.answer = arena.textOf(cells[0]);
    return run;
  }
};

TEST(ApplyLensCyclesTest, TheCallbacksCyclesPlusOneLookupAreTheCallersBudget) {
  LensHarness h;
  const auto closure = h.echoClosure();
  const auto lens    = h.makeLens(h.echoClosure(), std::nullopt);
  const auto direct  = h.viaClosure(closure, "x");
  const auto viaLens = h.viaLens(lens, "x");
  ASSERT_TRUE(direct.result.success) << direct.result.errorMessage;
  ASSERT_TRUE(viaLens.result.success) << viaLens.result.errorMessage;
  EXPECT_EQ(viaLens.answer, "x");
  EXPECT_EQ(direct.answer, "x");
  // ApplyClosure and ApplyLens each dispatch for one cycle and run the same
  // frame; ApplyLens adds the one link read that finds the lens record.
  EXPECT_EQ(viaLens.cycles, direct.cycles + 1);
}

TEST(ApplyLensCyclesTest,
     TheLookupIsPaidFromTheCallersBudgetAndFuelEndsTheNormalWay) {
  // A VM runs one stream cursor at a time, so each run has a harness of its
  // own. The smallest budget that lets a run finish is its cost.
  const auto minimum = [](const bool lens) -> std::size_t {
    for (std::size_t budget = 1; budget < 200; ++budget) {
      LensHarness h;
      const auto run =
          lens ? h.viaLens(h.makeLens(h.echoClosure(), std::nullopt), "x",
                           budget)
               : h.viaClosure(h.echoClosure(), "x", budget);
      if (run.result.success) return budget;
      EXPECT_EQ(run.result.errorMessage, std::string{maxCyclesMessage})
          << "budget " << budget;
    }
    return 0;
  };
  const auto viaClosure = minimum(false);
  const auto viaLens    = minimum(true);
  ASSERT_GT(viaClosure, 0U);
  EXPECT_EQ(viaLens, viaClosure + 1)
      << "the one link read that finds the lens record is charged";
}

TEST(ApplyLensRefusalTest, ACellThatIsNotALensRefusesByNameAndMintsNothing) {
  LensHarness h;
  const auto plain  = h.echoClosure();
  const auto before = h.arena.cellCount();
  const auto run    = h.viaLens(plain, "x");
  ASSERT_FALSE(run.result.success);
  EXPECT_THAT(run.result.errorMessage,
              testing::HasSubstr("is not a lens: it carries no lens record"));
  // The subject and the output the harness made are all that is new.
  EXPECT_LE(h.arena.cellCount() - before, 12U);
}

TEST(ApplyLensRefusalTest, AWriteThroughAGetOnlyLensRefusesByName) {
  LensHarness h;
  const auto lens  = h.makeLens(h.echoClosure(), std::nullopt);
  const auto apply = h.op(OpcodeKind::ApplyLens);
  h.core.bindInput(apply, lens);
  h.core.bindInput(apply, h.arena.makeCell("s"));
  h.core.bindInput(apply, h.arena.makeCell("r"));
  const auto out = h.arena.makeCell("out");
  h.core.bindOutput(apply, out);
  const auto run = h.vm.run(h.cursor(apply), 100);
  ASSERT_FALSE(run.success);
  EXPECT_THAT(run.errorMessage,
              testing::HasSubstr("has no put: callback, so it cannot be "
                                 "written through"));
}

TEST(ApplyLensRefusalTest, AWrongOperandCountRefusesByName) {
  LensHarness h;
  const auto lens  = h.makeLens(h.echoClosure(), std::nullopt);
  const auto apply = h.op(OpcodeKind::ApplyLens);
  h.core.bindInput(apply, lens);
  h.core.bindOutput(apply, h.arena.makeCell("out"));
  const auto run = h.vm.run(h.cursor(apply), 100);
  ASSERT_FALSE(run.success);
  EXPECT_THAT(run.errorMessage,
              testing::HasSubstr("ApplyLens requires a lens"));
}

TEST(ApplyLensHeldTest, ALensIsCapturedAndAssembledWithItsPutCallback) {
  LensHarness h;
  const auto lens  = h.makeLens(h.echoClosure(), h.echoClosure());
  auto program     = h.arena.mark();
  const auto image = captureClosure(h.vm, lens);
  ASSERT_TRUE(image) << image.error().message;
  ASSERT_TRUE(
      std::get<HeldClosureNode>(image->nodes[image->roots.front()]).lens);
  ASSERT_TRUE(
      std::get<HeldClosureNode>(image->nodes[image->roots.front()]).lens->put);
  ASSERT_TRUE(h.arena.release(program));
  const auto held = assembleClosure(h.vm, *image);
  ASSERT_TRUE(held) << held.error().message;
  const auto parts = lensOf(h.core, *held);
  ASSERT_TRUE(parts);
  ASSERT_TRUE(parts->put);
  // Each callback has its own witness.
  EXPECT_FALSE(heldClosureStaleReason(h.core, *held));
  EXPECT_FALSE(heldClosureStaleReason(h.core, *parts->put));
  const auto dimension = heldClosureDimension(h.core);
  ASSERT_TRUE(dimension);
  EXPECT_TRUE(heldClosureIsCurrent(h.arena, *dimension, *held));
  EXPECT_TRUE(heldClosureIsCurrent(h.arena, *dimension, *parts->put));
  const auto run = h.viaLens(*held, "again");
  ASSERT_TRUE(run.result.success) << run.result.errorMessage;
  EXPECT_EQ(run.answer, "again");
}

TEST(ApplyLensHeldTest, AClosureThatIsNotALensCapturesWithNoLensPart) {
  LensHarness h;
  const auto image = captureClosure(h.vm, h.echoClosure());
  ASSERT_TRUE(image);
  EXPECT_FALSE(
      std::get<HeldClosureNode>(image->nodes[image->roots.front()]).lens);
}

} // namespace
} // namespace zigzag::vortex

namespace xanadu::vql {
namespace {

using zigzag::CellRef;

struct Session {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  MultiStoreCoordinator coordinator{core};
  VQLEngine engine{coordinator};
  std::optional<std::string> retained;

  std::expected<std::vector<CellRef>, QueryExecutionError>
  run(const std::string_view query) {
    zigzag::vortex::VortexVM vm{core};
    QueryExecutor executor(engine, vm);
    auto result = executor.execute(query);
    retained    = executor.programRetainedBecause();
    return result;
  }

  struct Timed {
    std::expected<std::vector<CellRef>, QueryExecutionError> result;
    std::size_t cycles{};
    std::string disassembly;
  };
  Timed runTimed(const std::string_view query,
                 const std::optional<std::size_t> budget = std::nullopt) {
    zigzag::vortex::VortexVM vm{core};
    QueryExecutionOptions options;
    if (budget) options.maxCycles = *budget;
    QueryExecutor executor(engine, vm, options);
    const auto before = vm.totalCycles();
    auto result       = executor.execute(query);
    retained          = executor.programRetainedBecause();
    return {std::move(result), vm.totalCycles() - before,
            std::string{executor.disassembly()}};
  }

  /// The text of the one cell a query answers.
  std::string text(const std::string_view query) {
    const auto made = run(query);
    EXPECT_TRUE(made) << query << ": " << (made ? "" : made.error().message);
    if (!made || made->size() != 1) {
      ADD_FAILURE() << query << " answered " << (made ? made->size() : 0);
      return {};
    }
    return arena.textOf(made->front());
  }

  std::string refusal(const std::string_view query) {
    const auto made = run(query);
    if (made) {
      ADD_FAILURE() << "expected a refusal: " << query;
      return {};
    }
    return made.error().message;
  }

  bool isHeld(const CellRef cell) const {
    const auto dimension = zigzag::vortex::heldClosureDimension(core);
    return dimension &&
           zigzag::vortex::heldClosureIsCurrent(arena, *dimension, cell);
  }

  /// The first lens of a session names d.vortex.lens inside its program, which
  /// keeps that program, as the first view's dimensions do. One throwaway lens
  /// names it, and a collection moves the pin past it.
  void settleTheLensDimension() {
    settleTheDimension();
    // The lens is not the result, so the program that named the dimension is
    // kept as plain cells and holds no live closure for a collection to
    // decline on.
    ASSERT_TRUE(
        run(R"(def mk() := lens(get: \(.) .); let $l := mk(); return 1)"));
    std::vector<CellRef> none;
    (void)engine.reclaim(none);
    // And one lens held, as the first closure was, so that the first
    // collection's pin is behind the session.
    ASSERT_TRUE(
        run(R"(let $k := "k"; let $l := lens(get: \(.) $k); return $l)"));
    (void)engine.reclaim(none);
    makeGarbage(2);
    (void)engine.reclaim(none);
  }

  void makeGarbage(const int queries) {
    for (int i = 0; i < queries; ++i)
      ASSERT_TRUE(run("let $k := 1; return $k"));
  }

  /// The first hold names d.vortex.held, an older-cell write the first
  /// collection after it declines on; one throwaway collection moves the pin.
  void settleTheDimension() {
    ASSERT_TRUE(run(R"(let $f := \($x) $x; return $f)"));
    std::vector<CellRef> none;
    (void)engine.reclaim(none);
  }
};

/// One lens of the corpus, spelled once; the static run binds it as written,
/// the opcode run makes it inside a def, which only the opcode path can hold.
struct Spec {
  const char *name;
  const char *lens;
  /// A read of $item through $l, and what it answers (empty: nothing).
  const char *read;
  /// A write through $l and a read after it, or empty.
  const char *write;
  const char *after;
  /// Whether the callbacks are in the closure syntax, so the opcode path can
  /// make the lens. (A put that creates cells with % was not, until a write
  /// was allowed in a lambda body: design/projects/vortex-export-relocation.md
  /// section 27. Nothing in the corpus is outside the syntax now, and the
  /// refusal below stays for whatever is.)
  bool closureForm = true;
};

constexpr Spec corpus[] = {
    {"value get", R"(lens(get: \(.) ./value()))", "$item/$l", "", ""},
    {"value get and put",
     R"(lens(get: \(.) ./value(), put: \(cell, val) $cell/value($val)))",
     "$item/$l", R"(weave { $item/$l%"after" })", "$item/value()"},
    {"put that writes two cells",
     R"(lens(get: \(.) ./value(),
             put: \(cell, val) $cell/value($val)/+d.note%"touched"))",
     "$item/$l", R"(weave { $item/$l%"new" })", "$item/+d.note/value()"},
    {"last of several replacements",
     R"(lens(get: \(.) ./value(), put: \(cell, val) $cell/value($val)))",
     "$item/$l", R"(weave { $item/$l%"1"%"2" })", "$item/value()"},
    {"a get that finds nothing", R"(lens(get: \(.) ./+d.absent))", "$item/$l",
     "", ""},
};

std::string staticBinding(const Spec &spec) {
  return std::string{"let $l := "} + spec.lens + "; return $l";
}
std::string opcodeBinding(const Spec &spec) {
  return std::string{"def mk() := "} + spec.lens +
         "; let $l := mk(); return $l";
}

TEST(ApplyLensVqlTest, StaticAndOpcodePathsAgreeOverACorpus) {
  for (const Spec &spec : corpus) {
    SCOPED_TRACE(spec.name);
    Session fixed, dynamic;
    dynamic.settleTheLensDimension();
    for (auto *s : {&fixed, &dynamic}) {
      const auto item = s->arena.makeCell("before");
      s->engine.setVariable("item", item);
    }
    ASSERT_TRUE(fixed.run(staticBinding(spec)));
    const auto made = dynamic.run(opcodeBinding(spec));
    if (!spec.closureForm) {
      // Refused by name, not made wrongly: the static path is the only one.
      ASSERT_FALSE(made);
      EXPECT_THAT(made.error().message,
                  testing::HasSubstr("cannot be a closure"));
      continue;
    }
    ASSERT_TRUE(made) << made.error().message;
    // The two paths are the two different things they claim to be.
    EXPECT_EQ(fixed.engine.shapeCount(), 1U) << "static: syntax in the table";
    EXPECT_EQ(dynamic.engine.shapeCount(), 0U) << "opcode: cells, no table";
    ASSERT_EQ(made->size(), 1U);
    // A callback that names a dimension (./+d.absent) keeps its program.
    EXPECT_TRUE(dynamic.isHeld(made->front()) || dynamic.retained);
    dynamic.engine.setVariable("l", made->front());

    const auto a = fixed.run(spec.read);
    const auto b = dynamic.run(spec.read);
    ASSERT_TRUE(a) << a.error().message;
    ASSERT_TRUE(b) << b.error().message;
    ASSERT_EQ(a->size(), b->size());
    for (std::size_t i = 0; i < a->size(); ++i)
      EXPECT_EQ(fixed.arena.textOf((*a)[i]), dynamic.arena.textOf((*b)[i]));
    if (std::string{spec.write}.empty()) continue;
    const auto wa = fixed.run(spec.write);
    const auto wb = dynamic.run(spec.write);
    ASSERT_TRUE(wa) << wa.error().message;
    ASSERT_TRUE(wb) << wb.error().message;
    EXPECT_EQ(wa->size(), wb->size());
    EXPECT_EQ(fixed.text(spec.after), dynamic.text(spec.after));
  }
}

TEST(ApplyLensVqlTest, ARefusalOfThePutCallbackLeavesTheSourceUntouched) {
  for (const bool opcodePath : {false, true}) {
    SCOPED_TRACE(opcodePath);
    Session s;
    s.engine.setVariable("item", s.arena.makeCell("kept"));
    const char *lens = R"(lens(get: \(.) ./value(),
        put: \(cell, val) $cell/value($val)/+d.note%"half"/no_such_function()))";
    if (opcodePath) {
      const auto made = s.run(std::string{"def mk() := "} + lens +
                              "; let $l := mk(); return $l");
      // The unknown function is refused when the lens is compiled.
      EXPECT_FALSE(made);
      continue;
    }
    ASSERT_TRUE(s.run(std::string{"let $l := "} + lens + "; return $l"));
    const auto before = s.arena.cellCount();
    EXPECT_FALSE(s.run(R"(weave { $item/$l%"lost" })"));
    EXPECT_EQ(s.text("$item/value()"), "kept");
    (void)before;
  }
}

TEST(ApplyLensVqlTest, ACaptureIsTakenAtCreationAndSurvivesTheVariable) {
  Session s;
  s.settleTheLensDimension();
  s.engine.setVariable("item", s.arena.makeCell("x"));
  const auto made = s.run(R"(
    let $k := "captured"
    let $l := lens(get: \(.) $k, put: \(cell, val) $cell/value($k + $val))
    return $l)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  EXPECT_EQ(s.engine.shapeCount(), 0U);
  ASSERT_EQ(made->size(), 1U);
  EXPECT_TRUE(s.isHeld(made->front()));
  s.engine.setVariable("l", made->front());
  s.engine.setVariable("k", s.arena.makeCell("rebound"));
  EXPECT_EQ(s.text("$item/$l"), "captured");
}

TEST(ApplyLensVqlTest, ARunTimeLensIsUsedInsideAClosure) {
  Session s;
  s.settleTheLensDimension();
  s.engine.setVariable("item", s.arena.makeCell("seen"));
  // A static lens cannot be carried into a closure (kept, below); one made as
  // a value is an ordinary captured cell.
  EXPECT_EQ(s.text(R"(
    let $k := "k"
    let $l := lens(get: \(.) ./value(), put: \(cell, val) $cell/value($k + $val))
    let $f := \(y) $y/$l
    return $f($item))"),
            "seen");
}

TEST(ApplyLensVqlTest, ALensReturnedFromADefIsApplied) {
  Session s;
  s.engine.setVariable("item", s.arena.makeCell("seen"));
  EXPECT_EQ(s.text(R"(def mk() := lens(get: \(.) ./value());
                      let $l := mk()
                      return $item/$l)"),
            "seen");
}

TEST(ApplyLensVqlTest, ALensPassedAsAParameterIsReadAndWritten) {
  Session s;
  s.settleTheLensDimension();
  s.engine.setVariable("item", s.arena.makeCell("before"));
  const auto made = s.run(R"(
    let $k := "k:"
    let $l := lens(get: \(.) ./value(),
                   put: \(cell, val) $cell/value($k + $val))
    return $l)");
  ASSERT_TRUE(made) << made.error().message;
  s.engine.setVariable("l", made->front());
  EXPECT_EQ(s.text("def read($l, $x) := $x/$l; read($l, $item)"), "before");
  const auto written = s.run(
      R"(def weave write($l, $x) := { weave $x/$l%"after"; return $x; }; write($l, $item))");
  ASSERT_TRUE(written) << "a write through a parameter is routed to the "
                          "opcode: "
                       << written.error().message;
  EXPECT_EQ(s.text("$item/value()"), "k:after");
}

TEST(ApplyLensVqlTest, AHeldLensServesLaterQueriesAndSurvivesAReclaim) {
  Session s;
  s.settleTheLensDimension();
  s.makeGarbage(30);
  // Made by a query: a cell the host makes itself is one the session cannot
  // tell from a held number, and pins the collection below it.
  const auto itemMade = s.run(R"(let $k := "before"; return $k)");
  ASSERT_TRUE(itemMade);
  const auto item = itemMade->front();
  s.engine.setVariable("item", item);
  const auto made = s.run(R"(
    let $k := "wrote:"
    let $l := lens(get: \(.) ./value(),
                   put: \(cell, val) $cell/value($k + $val))
    return $l)");
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  const auto root = made->front();
  s.engine.setVariable("l", root);
  // A run that writes a cell older than itself keeps its program and pins the
  // arena below it, so the writes come after the collection.
  EXPECT_EQ(s.text("$item/$l"), "before");
  const auto beforeRun = s.runTimed("$item/$l");
  ASSERT_TRUE(beforeRun.result) << beforeRun.result.error().message;
  EXPECT_EQ(s.arena.textOf(beforeRun.result->front()), "before");

  std::vector<CellRef> results;
  const auto cellsBefore = s.arena.cellCount();
  const auto done        = s.engine.reclaim(results);
  ASSERT_TRUE(done) << VQLEngine::toString(done.error().reason);
  EXPECT_LT(done->cellsAfter, cellsBefore);
  const auto &bound = s.engine.variables().at("l");
  ASSERT_EQ(bound.size(), 1U);
  EXPECT_NE(bound.front(), root) << "the lens moved down past the garbage";
  EXPECT_TRUE(s.isHeld(bound.front()));
  const auto parts = zigzag::vortex::lensOf(s.core, bound.front());
  ASSERT_TRUE(parts);
  ASSERT_TRUE(parts->put);
  EXPECT_TRUE(s.isHeld(*parts->put)) << "its put callback moved with it";

  const auto afterRun = s.runTimed("$item/$l");
  ASSERT_TRUE(afterRun.result) << afterRun.result.error().message;
  EXPECT_EQ(s.arena.textOf(afterRun.result->front()), "before");
  EXPECT_EQ(afterRun.cycles, beforeRun.cycles);
  ASSERT_TRUE(s.run(R"(weave { $item/$l%"two" })"));
  EXPECT_EQ(s.text("$item/$l"), "wrote:two");
}

TEST(ApplyLensVqlTest,
     TheQueryChargesTheCallbacksCyclesAndRunsOutOfFuelNormally) {
  Session s;
  s.settleTheLensDimension();
  s.engine.setVariable("item", s.arena.makeCell("x"));
  const auto made = s.run(R"(
    let $k := "k"
    let $l := lens(get: \(.) ./value(), put: \(c, v) $c/value($k + $v))
    return $l)");
  ASSERT_TRUE(made) << made.error().message;
  s.engine.setVariable("l", made->front());
  const auto full = s.runTimed("$item/$l");
  ASSERT_TRUE(full.result) << full.result.error().message;
  EXPECT_THAT(full.disassembly, testing::HasSubstr("APPLY_LENS"));
  // The smallest budget that lets the query finish; one less ends it where
  // every other opcode's exhaustion ends a run.
  std::size_t minimum = 0;
  for (std::size_t budget = 1; budget <= 2 * full.cycles && !minimum; ++budget)
    if (s.runTimed("$item/$l", budget).result) minimum = budget;
  ASSERT_GT(minimum, 1U);
  const auto starved = s.runTimed("$item/$l", minimum - 1);
  ASSERT_FALSE(starved.result);
  EXPECT_THAT(
      starved.result.error().message,
      testing::HasSubstr(std::string{zigzag::vortex::maxCyclesMessage}));
  EXPECT_EQ(s.text("$item/value()"), "x");
}

TEST(ApplyLensVqlTest, AnotherEngineAppliesALensThePathCreated) {
  Session s;
  s.settleTheLensDimension();
  const auto item = s.arena.makeCell("elsewhere");
  const auto made = s.run(R"(
    let $k := "captured"
    let $l := lens(get: \(.) $k)
    return $l)");
  // A lens that is a value needs no table, so a second engine over the same
  // arena reads it: the "not statically known" refusal is for static lenses.
  ASSERT_TRUE(made) << made.error().message;
  VQLEngine other{s.coordinator};
  other.setVariable("l", made->front());
  other.setVariable("item", item);
  EXPECT_EQ(other.shapeCount(), 0U);
  zigzag::vortex::VortexVM vm{s.core};
  QueryExecutor executor(other, vm);
  const auto applied = executor.execute("$item/$l");
  ASSERT_TRUE(applied) << applied.error().message;
  ASSERT_EQ(applied->size(), 1U);
  EXPECT_EQ(s.arena.textOf(applied->front()), "captured");
}

TEST(ApplyLensVqlTest, AStaleHeldLensRefusesByName) {
  Session s;
  s.settleTheLensDimension();
  s.makeGarbage(10);
  const auto itemMade = s.run(R"(let $k := "x"; return $k)");
  ASSERT_TRUE(itemMade);
  s.engine.setVariable("item", itemMade->front());
  const auto firstCell = static_cast<std::uint32_t>(s.arena.cellCount());
  const auto made      = s.run(R"(
    let $k := "k"
    let $l := lens(get: \(.) ./value(), put: \(cell, val) $cell/value($k + $val))
    return $l)");
  ASSERT_TRUE(made) << made.error().message;
  const auto root = made->front();
  // A collection that does not know about held closures slides the lens down;
  // its witness still names the old epoch.
  std::vector<CellRef> cells;
  for (auto dense = firstCell; dense < s.arena.cellCount(); ++dense)
    cells.push_back(zigzag::ArenaManifold::refOf(dense));
  const auto moved = s.arena.reclaim(
      s.engine.reclaimFloor(), cells,
      [](CellRef, gleditor::cpp26::function_ref<void(CellRef)>) {},
      [](CellRef) { return true; });
  ASSERT_TRUE(moved);
  ASSERT_TRUE(moved->moved.contains(root));
  const auto slid = moved->moved.at(root);
  s.makeGarbage(5);
  s.engine.setVariable("l", slid);
  const auto message = s.refusal("$item/$l");
  EXPECT_THAT(message, testing::HasSubstr("ApplyLens"));
  EXPECT_THAT(message, testing::HasSubstr("stale"));
  EXPECT_THAT(s.refusal(R"(weave { $item/$l%"y" })"),
              testing::HasSubstr("stale"));
}

// The refusals that stay, each by name.
TEST(ApplyLensVqlTest, TheRefusalsThatStayStillRefuseByName) {
  Session s;
  s.settleTheLensDimension();
  s.engine.setVariable("item", s.arena.makeCell("x"));
  // A lens with no captures made at the top is syntax, and a lambda that names
  // it expands it where it applies it (vqlcapture): no longer a refusal.
  ASSERT_TRUE(s.run(R"(let $e := lens(get: \(.) ./value()) return $e)"));
  EXPECT_EQ(s.text(R"(let $f := \(y) $y/$e return $f($item))"), "x");
  // Host lens providers.
  EXPECT_THAT(s.refusal(R"(files("x"))"),
              testing::HasSubstr("host lens provider"));
  // Malformed lenses.
  EXPECT_THAT(s.refusal(R"(let $l := lens(put: \(c, v) $c) return $l)"),
              testing::HasSubstr("needs a get: callback"));
  // A yield mode, a direction and a bare % on a run-time lens.
  const auto made = s.run(R"(
    let $k := "k"
    let $l := lens(get: \(.) ./value(), put: \(cell, val) $cell/value($k + $val))
    return $l)");
  ASSERT_TRUE(made) << made.error().message;
  s.engine.setVariable("l", made->front());
  EXPECT_THAT(s.refusal("$item/$l!last"), testing::HasSubstr("yield mode"));
  EXPECT_THAT(s.refusal("weave { $item/$l% }"),
              testing::HasSubstr("needs a replacement value"));
  // A write through a variable that is not a lens is the opcode's refusal.
  s.engine.setVariable("plain", s.arena.makeCell("not a lens"));
  EXPECT_THAT(s.refusal(R"(weave { $item/$plain%"y" })"),
              testing::Not(testing::IsEmpty()));
  EXPECT_EQ(s.text("$item/value()"), "x");
}

// N1: a lens whose get captures a closure used to be refused as a nested
// closure and keep its program. It is held now, and applied after the program
// is gone.
TEST(ApplyLensVqlTest, ALensWhoseGetCapturesAClosureIsHeldAndApplied) {
  Session s;
  s.settleTheLensDimension();
  const auto itemMade = s.run(R"(let $k := "before"; return $k)");
  ASSERT_TRUE(itemMade);
  s.engine.setVariable("item", itemMade->front());
  const auto nested = s.run(R"(
    let $f := \($y) $y/value()
    let $l := lens(get: \(.) $f(.))
    return $l)");
  ASSERT_TRUE(nested) << nested.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  s.engine.setVariable("l", nested->front());
  EXPECT_TRUE(s.isHeld(nested->front()));
  EXPECT_EQ(s.text("$item/$l"), "before");
}

} // namespace
} // namespace xanadu::vql
