/**
 * @file vql_lambdaweave_test.cpp
 * @brief Card "lambdaweave" (design/projects/vortex-export-relocation.md,
 *        section 27): a lens write (`weave`) may stand in a VQL lambda body.
 *        Written in VQL source: applied live, held by settle and applied
 *        after the program is released (writing into the applier's arena),
 *        exported or promoted, reloaded and run, through a static and a
 *        run-time lens, with the identity of a shared captured closure, and
 *        each refusal by name.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_result_probe.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/vortex_host.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimVector;
namespace fs = std::filesystem;

struct TempDir {
  fs::path path =
      test_support::scratchRoot() /
      ("vql_lambdaweave_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

// -- the corpus ---------------------------------------------------------------

struct Case {
  std::string name;
  /// `let` statements that make the lens, ending in a semicolon.
  std::string make;
  /// The lambda over the subject $x and the replacement $v.
  std::string lambda;
  /// What is read after `let $r := <call>`.
  std::string observe;
};

std::vector<Case> corpus() {
  const std::string get        = R"(get: \(.) ./value())";
  const std::string blockWeave = R"(\($x, $v) { weave $x/$l%$v })";
  return {
      // The put is a static lens: expanded where the lambda applies it.
      {"static/block",
       "let $l := lens(" + get + R"(, put: \(c, v) $c/value($v)); )",
       blockWeave, "$one/value()"},
      // A weave is a path written for effect, so the bare path is the same
      // write; its value is the written cell.
      {"static/path",
       "let $l := lens(" + get + R"(, put: \(c, v) $c/value($v)); )",
       R"(\($x, $v) $x/$l%$v)", "$r/value()"},
      // A put that also grows the subject: the write is more than a value.
      {"static/grows",
       "let $l := lens(" + get +
           R"(, put: \(c, v) $c/value($v)/+d.note%"touched"); )",
       blockWeave, "$one/+d.note/value()"},
      // A put that captures a variable makes the lens a run-time value, a
      // held closure the lambda captures and applies with ApplyLens.
      {"runtime/block",
       R"(let $k := "k:"; let $l := lens()" + get +
           R"(, put: \(c, v) $c/value($k + $v)); )",
       blockWeave, "$one/value()"},
      {"runtime/path",
       R"(let $k := "k:"; let $l := lens()" + get +
           R"(, put: \(c, v) $c/value($k + $v)); )",
       R"(\($x, $v) $x/$l%$v)", "$r/value()"},
  };
}

/// One subject with a tag and a chain of two refs, so a path over d.ref
/// reaches exactly one cell and every shape above applies.
void populateSubject(ArenaManifold &arena, VortexCore &core,
                     const CellRef subject) {
  const auto attach = [&](const CellRef owner, const char *dimension,
                          const char *text) {
    const auto cell = arena.makeCell(text);
    zigzag::expectWritten(arena.link(owner, core.findOrMintDimension(dimension),
                                     DimVector::POS, cell));
    return cell;
  };
  attach(subject, "d.tag", "red");
  const auto first = attach(subject, "d.ref", "r1");
  attach(first, "d.ref", "r2");
  (void)core.findOrMintDimension("d.note");
}

// -- a session: live and held
// --------------------------------------------------

struct Session {
  ArenaManifold arena;
  VortexCore core{arena};
  xanadu::vql::MultiStoreCoordinator coordinator{core};
  xanadu::vql::VQLEngine engine{coordinator};
  std::optional<std::string> retained;
  CellRef subject{};

  Session() {
    subject = arena.makeCell("subject");
    populateSubject(arena, core, subject);
    engine.setVariable("one", subject);
  }

  std::expected<std::vector<CellRef>, xanadu::vql::QueryExecutionError>
  run(const std::string_view query) {
    VortexVM vm{core};
    xanadu::vql::QueryExecutor executor(engine, vm);
    auto result = executor.execute(query);
    retained    = executor.programRetainedBecause();
    return result;
  }

  std::vector<std::string> texts(const std::string_view query) {
    const auto made = run(query);
    if (!made) return {"refused: " + made.error().message};
    std::vector<std::string> out;
    for (const CellRef cell : *made) {
      // A scalar (the verdict of ShapeHolds) has no text of its own.
      const auto number = arena.asInt64(cell);
      out.push_back(number ? "#" + std::to_string(*number)
                           : arena.textOf(cell));
    }
    return out;
  }

  /// The first hold of a session names d.vortex.held, an older-cell write the
  /// first collection after it declines on; one throwaway collection moves
  /// the pin, as in held_closure_test.cpp.
  void settleTheDimension() {
    ASSERT_TRUE(run(R"(let $w := { +d.warm }; let $f := \($x) $x; return $f)"));
    std::vector<CellRef> none;
    (void)engine.reclaim(none);
  }

  /// A run-time lens names d.vortex.lens as well, one more dimension the
  /// first collection after it declines on (as in vql_apply_lens_test.cpp).
  void settleTheLensDimension() {
    settleTheDimension();
    ASSERT_TRUE(
        run(R"(def mk() := lens(get: \(.) .); let $l := mk(); return 1)"));
    std::vector<CellRef> none;
    (void)engine.reclaim(none);
    ASSERT_TRUE(
        run(R"(let $k := "k"; let $l := lens(get: \(.) $k); return $l)"));
    (void)engine.reclaim(none);
    for (int i = 0; i < 2; ++i) ASSERT_TRUE(run("let $k := 1; return $k"));
    (void)engine.reclaim(none);
  }
};

std::vector<std::string> live(const Case &c) {
  Session s;
  return s.texts(c.make + "let $f := " + c.lambda +
                 "; let $r := $f($one, \"after\"); return " + c.observe);
}

std::vector<std::string> held(const Case &c) {
  Session s;
  s.settleTheLensDimension();
  const auto made = s.run(c.make + "let $g := " + c.lambda + "; return $g");
  EXPECT_TRUE(made) << c.name << ": " << (made ? "" : made.error().message);
  if (!made || made->size() != 1)
    return {"no closure: " + (made ? std::to_string(made->size()) + " results"
                                   : made.error().message)};
  EXPECT_FALSE(s.retained) << c.name << ": " << s.retained.value_or("");
  const auto dimension = heldClosureDimension(s.core);
  EXPECT_TRUE(dimension &&
              heldClosureIsCurrent(s.arena, *dimension, made->front()))
      << c.name << ": settle did not hold the closure";
  s.engine.setVariable("g", made->front());
  return s.texts("let $r := $g($one, \"after\"); return " + c.observe);
}

TEST(VqlLambdaWeaveTest, ALensWriteIsAppliedLiveFromALambdaThatNamesTheHandle) {
  for (const auto &c : corpus()) {
    SCOPED_TRACE(c.name);
    const auto result = live(c);
    ASSERT_FALSE(result.empty());
    EXPECT_THAT(result.front(), testing::Not(HasSubstr("refused")));
    EXPECT_FALSE(result.front().empty()) << "the handle did its work";
  }
}

TEST(VqlLambdaWeaveTest,
     ALensWriteIsHeldBySettleAndAppliedAfterTheProgramIsGone) {
  for (const auto &c : corpus()) {
    SCOPED_TRACE(c.name);
    EXPECT_EQ(held(c), live(c));
  }
}

// -- exported and promoted
// -----------------------------------------------------

/// The world a compiled program is run in: the home cell is the subject, and
/// a path case holds its path value as `$h`.
struct World {
  ArenaManifold &arena;
  VortexCore &core;
};

xanadu::vql::CompilationOptions populate(const World &w, const Case & /*c*/) {
  populateSubject(w.arena, w.core, w.core.home());
  xanadu::vql::CompilationOptions options;
  options.initialBindings["one"] = {w.core.home()};
  return options;
}

std::string render(const ArenaManifold &arena, const CellRef cell) {
  const auto number = arena.asInt64(cell);
  return number ? "#" + std::to_string(*number) : arena.textOf(cell);
}

std::string programOf(const Case &c) {
  return c.make + "let $f := " + c.lambda +
         "; let $r := $f($one, \"after\"); return " + c.observe;
}

std::vector<std::string> textsAt(const ArenaManifold &arena, VortexVM &vm,
                                 const std::vector<CellRef> &ports) {
  std::vector<std::string> texts;
  for (const auto port : ports)
    for (const auto cell : vm.resultCells(port))
      texts.push_back(render(arena, cell));
  return texts;
}

/// Runs the entry of a saved store and reads what the Halt's operands hold.
std::vector<std::string> runReloaded(xanadu::Store &reloaded,
                                     const std::optional<CellRef> entry) {
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  const auto start =
      entry ? entry
            : arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!start) return {"no entry"};
  const auto run = vm.run(vm.spawnCursor(*start, "vql-lambdaweave"), 50000);
  if (!run.success) return {"refused: " + run.errorMessage};
  auto current = *start;
  auto next    = arena.linked(current, core.dims().spin, DimVector::POS);
  while (next && vm.getOpcodeKind(*next) != OpcodeKind::Halt) {
    current = *next;
    next    = arena.linked(current, core.dims().spin, DimVector::POS);
  }
  if (!next) return {"no halt"};
  const auto probe = test_support::resultProbeAtEnd(core, vm, *start);
  if (!probe) return {"no result probe"};
  return textsAt(arena, vm, core.inputsOf(*probe));
}

std::vector<std::string> runCompiled(const Case &c) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  const World w{arena, core};
  const auto options = populate(w, c);
  xanadu::vql::MultiStoreCoordinator coordinator{core};
  xanadu::vql::VQLCompiler compiler(coordinator, vm);
  const auto compiled = compiler.compile(programOf(c), options);
  EXPECT_TRUE(compiled.success) << compiled.errorMessage;
  if (!compiled.success || !compiled.cursor) return {"compile refused"};
  const auto run = vm.run(*compiled.cursor, 50000);
  if (!run.success) return {"refused: " + run.errorMessage};
  return textsAt(arena, vm, compiled.resultSlots);
}

std::vector<std::string> exportAndRun(const Case &c) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    ArenaManifold arena;
    VortexCore core{arena};
    VortexVM vm{core};
    const auto options = populate(World{arena, core}, c);
    xanadu::vql::MultiStoreCoordinator coordinator{core};
    xanadu::vql::VQLCompiler compiler(coordinator, vm);
    const auto compiled = compiler.compile(programOf(c), options);
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    if (!compiled.success || !compiled.terminalOpcode)
      return {"compile refused"};
    test_support::attachResultProbe(core, vm, *compiled.terminalOpcode,
                                    compiled.resultSlots);
    // A run-time lens is applied by ApplyLens; a static one is expanded.
    if (c.name.starts_with("runtime"))
      EXPECT_TRUE(std::ranges::any_of(compiled.generatedOpcodes,
                                      [&](const CellRef op) {
                                        const auto k = vm.getOpcodeKind(op);
                                        return k && *k == OpcodeKind::ApplyLens;
                                      }))
          << "ApplyLens was not emitted";
    xanadu::Store store(scroll);
    compiler.exportToStore(store);
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  return runReloaded(reloaded, std::nullopt);
}

std::vector<std::string> promoteAndRun(const Case &c) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  CellRef entry{};
  {
    xanadu::Store store(scroll);
    const auto genesis = store.sliceGenesis({});
    const auto base    = store.rebuildManifold(genesis);
    VortexHost host(&base);
    auto &ctx          = host.primaryContext();
    const auto options = populate(World{ctx.arena, ctx.core}, c);
    xanadu::vql::MultiStoreCoordinator coordinator{ctx.core};
    xanadu::vql::VQLCompiler compiler(coordinator, ctx.vm);
    const auto compiled = compiler.compile(programOf(c), options);
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    if (!compiled.success || !compiled.entryOpcode || !compiled.terminalOpcode)
      return {"compile refused"};
    test_support::attachResultProbe(ctx.core, ctx.vm, *compiled.terminalOpcode,
                                    compiled.resultSlots);
    const auto promoted =
        host.promoteAndAttachToStore(*compiled.entryOpcode, zigzag::noCell,
                                     "d.spin", DimVector::POS, store, genesis);
    if (!promoted) return {"promote refused"};
    entry = promoted->cells.front();
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  return runReloaded(reloaded, entry);
}

TEST(VqlLambdaWeaveTest, ALensWriteRunsAsBuiltAfterExportAndAfterPromote) {
  for (const auto &c : corpus()) {
    SCOPED_TRACE(c.name);
    const auto want = runCompiled(c);
    ASSERT_FALSE(want.empty());
    ASSERT_THAT(want.front(), testing::Not(HasSubstr("refused")));
    ASSERT_FALSE(want.front().empty());
    EXPECT_EQ(exportAndRun(c), want) << "export";
    EXPECT_EQ(promoteAndRun(c), want) << "promote";
  }
}

// -- the write lands in the applier's arena, never in a store (R8)
// -------------

/// A store holding one cell, and an arena over its manifold: the cell is a
/// base cell, so a write to it shadows the slot in the arena.
struct BaseSession {
  xanadu::Store store;
  xanadu::MicroversionId at;
  CellRef first{};
  zigzag::Manifold base;
  std::unique_ptr<ArenaManifold> arena;
  std::unique_ptr<VortexCore> core;
  std::unique_ptr<xanadu::vql::MultiStoreCoordinator> coordinator;
  std::unique_ptr<xanadu::vql::VQLEngine> engine;

  BaseSession() {
    at          = store.sliceGenesis(xanadu::MicroversionId{});
    at          = store.makeCell(at, "first");
    first       = store.cellRefOf(at).value();
    base        = store.rebuildManifold(at);
    arena       = std::make_unique<ArenaManifold>(&base, store);
    core        = std::make_unique<VortexCore>(*arena);
    coordinator = std::make_unique<xanadu::vql::MultiStoreCoordinator>(*core);
    engine      = std::make_unique<xanadu::vql::VQLEngine>(*coordinator);
    engine->setVariable("one", first);
  }

  std::expected<std::vector<CellRef>, xanadu::vql::QueryExecutionError>
  run(const std::string_view query) {
    VortexVM vm{*core};
    xanadu::vql::QueryExecutor executor(*engine, vm);
    return executor.execute(query);
  }
};

TEST(VqlLambdaWeaveTest,
     AWriteThroughAHeldClosureShadowsABaseCellAndMintsNoOp) {
  for (const bool runtime : {false, true}) {
    SCOPED_TRACE(runtime ? "runtime" : "static");
    BaseSession s;
    const auto opsBefore = s.store.opCount();
    const std::string lens =
        runtime
            ? R"(let $k := "k:"; let $l := lens(get: \(.) ./value(), put: \(c, v) $c/value($k + $v)); )"
            : R"(let $l := lens(get: \(.) ./value(), put: \(c, v) $c/value($v)); )";
    const auto held =
        s.run(lens + R"(let $g := \($x, $v) { weave $x/$l%$v }; return $g)");
    ASSERT_TRUE(held) << held.error().message;
    s.engine->setVariable("g", held->front());
    // Applied by a later program, which owns the arena the write goes to.
    const auto done =
        s.run(R"(let $r := $g($one, "after"); return $one/value())");
    ASSERT_TRUE(done) << done.error().message;
    EXPECT_EQ(s.arena->textOf(done->front()), runtime ? "k:after" : "after");
    EXPECT_TRUE(s.arena->holdsOwn(s.first)) << "the arena shadows the slot";
    EXPECT_EQ(s.store.opCount(), opsBefore) << "evaluation mints no operation";
    const auto fresh = s.store.rebuildManifold(s.at);
    EXPECT_FALSE(fresh.slot(s.first)->valueKind) << "the store is untouched";
  }
}

// -- identity: a shared captured closure is one closure (N2, N3) --------------

TEST(VqlLambdaWeaveTest, TwoLambdasOverOneRunTimeLensShareItsImage) {
  const std::string lens =
      R"(let $k := "k:"; let $l := lens(get: \(.) ./value(), put: \(c, v) $c/value($k + $v)); )";
  const std::string a  = R"(let $a := \($x, $v) { weave $x/$l%$v }; )";
  const std::string b  = R"(let $b := \($x, $v) { weave $x/$l%$v }; )";
  const auto cellsHeld = [&](const std::string &returned) {
    Session s;
    s.settleTheLensDimension();
    const auto before = s.arena.cellCount();
    const auto made   = s.run(lens + a + b + "return " + returned);
    EXPECT_TRUE(made) << (made ? "" : made.error().message);
    EXPECT_FALSE(s.retained) << s.retained.value_or("");
    return s.arena.cellCount() - before;
  };
  const auto both  = cellsHeld("$a, $b");
  const auto alone = cellsHeld("$a");
  EXPECT_LT(both, 2 * alone) << "the lens is one node under both lambdas";
}

TEST(VqlLambdaWeaveTest, AWriteThroughTheSharedLensIsSeenByBothLambdas) {
  Session s;
  s.settleTheLensDimension();
  const auto made = s.run(
      R"(let $k := "k:"; let $l := lens(get: \(.) ./value(), put: \(c, v) $c/value($k + $v));
         let $a := \($x, $v) { weave $x/$l%$v };
         let $b := \($x, $v) { weave $x/$l%$v };
         return $a, $b, $l)");
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_EQ(made->size(), 3U);
  s.engine.setVariable("a", (*made)[0]);
  s.engine.setVariable("b", (*made)[1]);
  s.engine.setVariable("l", (*made)[2]);
  EXPECT_EQ(s.texts(R"(let $r := $a($one, "x"); return $one/$l)"),
            std::vector<std::string>{"k:x"});
  EXPECT_EQ(s.texts(R"(let $r := $b($one, "y"); return $one/$l)"),
            std::vector<std::string>{"k:y"});
}

TEST(VqlLambdaWeaveTest, ALambdaMadeLaterNamesTheLensAnEarlierQueryHeld) {
  Session s;
  s.settleTheLensDimension();
  const auto lens = s.run(
      R"(let $k := "k:"; let $l := lens(get: \(.) ./value(), put: \(c, v) $c/value($k + $v)); return $l)");
  ASSERT_TRUE(lens) << lens.error().message;
  s.engine.setVariable("l", lens->front());
  const auto made =
      s.run(R"(let $a := \($x, $v) { weave $x/$l%$v }; return $a)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  const auto uses = s.core.findDimension(heldClosureUsesDimensionName);
  ASSERT_TRUE(uses);
  EXPECT_TRUE(s.arena.linked(made->front(), *uses, DimVector::POS))
      << "the lambda names the held lens (N3) and does not copy it";
  s.engine.setVariable("a", made->front());
  EXPECT_EQ(s.texts(R"(let $r := $a($one, "z"); return $one/$l)"),
            std::vector<std::string>{"k:z"});
}

// -- refused, by name
// -----------------------------------------------------------

TEST(VqlLambdaWeaveTest, AWeaveThroughALensWithNoPutIsRefusedByName) {
  Session s;
  const auto statics = s.texts(
      R"(let $l := lens(get: \(.) ./value()); let $w := \($x, $v) { weave $x/$l%$v }; let $r := $w($one, "a"); return $one/value())");
  ASSERT_EQ(statics.size(), 1U);
  EXPECT_THAT(statics.front(), HasSubstr("has no put: callback"));
  const auto runtime = s.texts(
      R"(let $k := "k"; let $l := lens(get: \(.) $k); let $w := \($x, $v) { weave $x/$l%$v }; let $r := $w($one, "a"); return 1)");
  ASSERT_EQ(runtime.size(), 1U);
  EXPECT_THAT(runtime.front(), HasSubstr("has no put: callback"));
}

TEST(VqlLambdaWeaveTest,
     AStaleHeldLensIsRefusedByNameWhereTheLambdaWritesThroughIt) {
  Session s;
  s.settleTheLensDimension();
  const auto lens = s.run(
      R"(let $k := "k:"; let $l := lens(get: \(.) ./value(), put: \(c, v) $c/value($k + $v)); return $l)");
  ASSERT_TRUE(lens) << lens.error().message;
  const auto dimension = heldClosureDimension(s.core);
  ASSERT_TRUE(dimension);
  const auto witness =
      s.arena.linked(lens->front(), *dimension, DimVector::POS);
  ASSERT_TRUE(witness);
  ASSERT_TRUE(s.arena.setValueBits(*witness, xanadu::ValueKind::Int64, 12345));
  s.engine.setVariable("l", lens->front());
  const auto texts = s.texts(
      R"(let $w := \($x, $v) { weave $x/$l%$v }; let $r := $w($one, "a"); return $one/value())");
  ASSERT_EQ(texts.size(), 1U);
  EXPECT_THAT(texts.front(), HasSubstr("refused"));
  EXPECT_THAT(texts.front(), HasSubstr("stale"));
  EXPECT_EQ(s.arena.textOf(s.subject), "subject");
}

} // namespace
