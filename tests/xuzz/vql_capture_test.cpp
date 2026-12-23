/**
 * @file vql_capture_test.cpp
 * @brief Card "vqlcapture" (design/projects/vortex-export-relocation.md,
 *        section 26): a VQL lambda may name a shape, a path or a lens
 *        variable of its scope. Written in VQL source, each of ApplyPath,
 *        ShapeHolds, ApplyShape and ShapeProject is applied live, held by
 *        settle and applied after its program is released, and exported or
 *        promoted, reloaded and run, equal to the live run.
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
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/path_syntax.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"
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
      ("vql_capture_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

// -- the corpus ---------------------------------------------------------------

/// What a handle is made of: a plain rule, a shape composed of another, and a
/// rule whose target is a path (a path value of two steps for ApplyPath).
enum class Form { Plain, Nested, PathStep };

struct Case {
  std::string name;
  /// `let` statements that make the handle, ending in a semicolon.
  std::string make;
  /// The lambda over $x, naming the handle.
  std::string lambda;
  /// What is read after `let $r := <call>`.
  std::string observe;
  /// A path functor the session holds as `$h` (a path value cannot be made
  /// inside the query that names it: a `let` of a functor stays a functor).
  std::string pathFunctor;
};

std::string shapeMake(const bool masks, const Form form) {
  switch (form) {
  case Form::Plain:
    return masks ? "let $s := { +d.tag, +d.ref }; "
                 : "let $s := { +d.tag, +d.mark: \"x\" }; ";
  case Form::Nested:
    return masks ? "let $a := { +d.tag }; let $s := { $a, +d.ref }; "
                 : "let $a := { +d.tag }; let $s := { $a, +d.mark: \"x\" }; ";
  case Form::PathStep:
    return "let $s := { +d.tag, +d.mark: /+d.ref/+d.ref }; ";
  }
  return {};
}

std::vector<Case> corpus() {
  std::vector<Case> cases;
  const auto addShape = [&](const std::string &opcode, const bool masks,
                            const std::string &lambda,
                            const std::string &observe) {
    for (const auto form : {Form::Plain, Form::Nested, Form::PathStep}) {
      if (masks && form == Form::PathStep) continue;
      cases.push_back({opcode + "/" + std::to_string(static_cast<int>(form)),
                       shapeMake(masks, form),
                       lambda,
                       observe,
                       {}});
    }
  };
  addShape("ApplyShape", false, R"(\($x) apply_shape($x, $s))",
           "$one/+d.mark/value()");
  addShape("ShapeProject", true, R"(\($x) project($x, $s))",
           "$r/+d.tag/value()");
  // The candidate is the cell the step reaches (r1, which has a d.ref).
  for (const auto form : {Form::Plain, Form::Nested})
    cases.push_back({"ShapeHolds/" + std::to_string(static_cast<int>(form)),
                     form == Form::Plain
                         ? "let $s := { +d.ref }; "
                         : "let $a := { +d.ref }; let $s := { $a, +d.ref }; ",
                     R"(\($x) $x/+d.ref[$s])",
                     "$r/value()",
                     {}});
  cases.push_back(
      {"ApplyPath/0", "", R"(\($x) $x/$h)", "$r/value()", "/+d.ref"});
  cases.push_back(
      {"ApplyPath/2", "", R"(\($x) $x/$h)", "$r/value()", "/+d.ref/+d.ref"});
  // A static lens named in a lambda: expanded where the lambda applies it, so
  // nothing is captured and the closure needs no handle held with it.
  cases.push_back({"Lens/get",
                   R"(let $l := lens(get: \(.) ./+d.tag); )",
                   R"(\($i) $i/$l)",
                   "$r/value()",
                   {}});
  return cases;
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
  (void)core.findOrMintDimension("d.mark");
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

  void bindPath(const std::string &functor) {
    if (functor.empty()) return;
    const auto made = run("let $p := " + functor + "; return $p");
    ASSERT_TRUE(made) << made.error().message;
    engine.setVariable("h", made->front());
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
};

std::vector<std::string> live(const Case &c) {
  Session s;
  s.bindPath(c.pathFunctor);
  return s.texts(c.make + "let $f := " + c.lambda +
                 "; let $r := $f($one); return " + c.observe);
}

std::vector<std::string> held(const Case &c) {
  Session s;
  s.settleTheDimension();
  s.bindPath(c.pathFunctor);
  const auto made = s.run(c.make + "let $g := " + c.lambda + "; return $g");
  EXPECT_TRUE(made) << c.name << ": " << (made ? "" : made.error().message);
  if (!made || made->size() != 1)
    return {"no closure: " + (made ? std::to_string(made->size()) + " results"
                                   : made.error().message)};
  EXPECT_FALSE(s.retained) << c.name << ": " << s.retained.value_or("");
  const auto object = zigzag::runtimeObjectOf(s.arena, made->front(),
                                              s.core.dims().runtimeObjectClaim);
  EXPECT_TRUE(object && *object == made->front())
      << c.name << ": settle did not carry the closure";
  s.engine.setVariable("g", made->front());
  return s.texts("let $r := $g($one); return " + c.observe);
}

TEST(VqlCaptureTest, EachOpcodeIsAppliedLiveFromALambdaThatNamesTheHandle) {
  for (const auto &c : corpus()) {
    SCOPED_TRACE(c.name);
    const auto result = live(c);
    ASSERT_FALSE(result.empty());
    EXPECT_THAT(result.front(), testing::Not(HasSubstr("refused")));
    EXPECT_FALSE(result.front().empty()) << "the handle did its work";
  }
}

TEST(VqlCaptureTest, EachOpcodeIsHeldBySettleAndAppliedAfterTheProgramIsGone) {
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

xanadu::vql::CompilationOptions populate(const World &w, const Case &c) {
  populateSubject(w.arena, w.core, w.core.home());
  xanadu::vql::CompilationOptions options;
  options.initialBindings["one"] = {w.core.home()};
  if (!c.pathFunctor.empty()) {
    xanadu::vql::Parser parser(c.pathFunctor);
    const auto steps = xanadu::vql::classifyFunctorPath(
        std::get<xanadu::vql::PathExpression>(parser.parseQuery().expr));
    EXPECT_TRUE(steps.has_value());
    const auto path = zigzag::vortex::mintPath(
        w.core, zigzag::vortex::ensurePathDimensions(w.core), *steps, 8);
    EXPECT_TRUE(path.has_value());
    if (path) options.initialBindings["h"] = {*path};
  }
  return options;
}

std::string render(const ArenaManifold &arena, const CellRef cell) {
  const auto number = arena.asInt64(cell);
  return number ? "#" + std::to_string(*number) : arena.textOf(cell);
}

std::string programOf(const Case &c) {
  return c.make + "let $f := " + c.lambda + "; let $r := $f($one); return " +
         c.observe;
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
  const auto run = vm.run(vm.spawnCursor(*start, "vql-capture"), 50000);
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
    // The opcode is in the program: the lambda body emitted it.
    const auto kind = c.name.substr(0, c.name.find('/'));
    if (kind != "Lens") {
      EXPECT_TRUE(std::ranges::any_of(compiled.generatedOpcodes,
                                      [&](const CellRef op) {
                                        const auto k = vm.getOpcodeKind(op);
                                        return k && opcodeInfo(*k).identifier ==
                                                        kind;
                                      }))
          << kind << " was not emitted";
    }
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

TEST(VqlCaptureTest, EachOpcodeRunsAsBuiltAfterExportAndAfterPromote) {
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

// -- a stale handle, refused by name
// ---------------------------------------------

TEST(VqlCaptureTest, AStaleShapeNamedByALambdaIsRefusedByName) {
  Session s;
  const auto made = s.run("let $s := { +d.tag, +d.mark: \"x\" }; return $s");
  ASSERT_TRUE(made) << made.error().message;
  const auto handle = made->front();
  s.engine.setVariable("s", handle);
  const auto dims = zigzag::vortex::findShapeDimensions(s.core);
  ASSERT_TRUE(dims);
  const auto witness = s.arena.linked(handle, dims->epoch, DimVector::POS);
  ASSERT_TRUE(witness);
  ASSERT_TRUE(s.arena.setValueBits(*witness, xanadu::ValueKind::Int64, 12345));
  const auto texts =
      s.texts(R"(let $f := \($x) apply_shape($x, $s); return $f)");
  ASSERT_EQ(texts.size(), 1U);
  EXPECT_THAT(texts.front(), HasSubstr("refused"));
  EXPECT_THAT(texts.front(), HasSubstr("shape value '$s'"));
}

TEST(VqlCaptureTest, AStalePathNamedByALambdaIsNeverHeldAndRefusesWhenApplied) {
  Session s;
  s.bindPath("/+d.ref");
  const auto handle = s.engine.variables().at("h").front();
  const auto dims   = zigzag::vortex::findPathDimensions(s.core);
  ASSERT_TRUE(dims);
  const auto witness = s.arena.linked(handle, dims->epoch, DimVector::POS);
  ASSERT_TRUE(witness);
  ASSERT_TRUE(s.arena.setValueBits(*witness, xanadu::ValueKind::Int64, 12345));
  const auto applied = s.texts(
      R"(let $f := \($x) $x/$h; let $r := $f($one); return $r/value())");
  ASSERT_EQ(applied.size(), 1U);
  EXPECT_THAT(applied.front(), HasSubstr("released and its number reused"));
  const auto made = s.run(R"(let $g := \($x) $x/$h; return $g)");
  if (made) {
    // The closure shares the path handle by reference; applying it refuses.
    s.engine.setVariable("g", made->front());
    const auto again = s.texts("let $r := $g($one); return $r/value()");
    ASSERT_EQ(again.size(), 1U);
    EXPECT_THAT(again.front(), HasSubstr("released and its number reused"));
  } else {
    EXPECT_THAT(made.error().message, HasSubstr("stale"));
  }
}

} // namespace
