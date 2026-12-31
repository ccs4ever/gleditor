/**
 * @file handle_export_run_test.cpp
 * @brief The four shape and path opcodes are exportable (card C2 of
 *        design/projects/vortex-export-relocation.md, section 17): a program
 *        that applies a handle runs identically after it is exported (or
 *        promoted), saved and reloaded.
 *
 * Each case builds the same world twice: once run where it was built, and once
 * persisted by one of the two roads (exportProgram, and the zigzag palette's
 * promoteAndAttachToStore), saved, loaded into a fresh arena and run from the
 * entry instruction. What each run left behind is compared as text. The
 * refusals that stay are pinned by name: a handle the program computes, and
 * the capture of a handle in a held closure (the latter in
 * held_closure_test.cpp).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/path_syntax.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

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
      ("handle_export_run_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

/// The pieces of a session a program is built in or run in.
struct Env {
  ArenaManifold &arena;
  VortexCore &core;
  VortexVM &vm;
};

/// What a handle's shape is made of: a plain rule, a shape composed of another
/// (a d.vortex.nested reference), and a rule whose target is a path (path
/// steps, each with a d.vortex.dim reference).
enum class Form { Plain, Nested, PathStep };

/// ShapeProject takes masks only (assignments belong to ApplyShape), so its
/// shapes keep the same structure without a target.
std::string shapeScript(const OpcodeKind kind, const Form form) {
  const bool masks = kind == OpcodeKind::ShapeProject;
  switch (form) {
  case Form::Plain:
    return masks ? "let $s := { +d.tag, +d.ref } return $s"
                 : "let $s := { +d.tag, +d.mark: \"x\" } return $s";
  case Form::Nested:
    return masks ? "let $a := { +d.tag } let $b := { $a, +d.ref } return $b"
                 : "let $a := { +d.tag } let $b := { $a, +d.mark: \"x\" } "
                   "return $b";
  case Form::PathStep:
    return "let $s := { +d.tag, +d.mark: /+d.ref/+d.ref } return $s";
  }
  return {};
}

struct Built {
  CellRef op{};
  CellRef subject{};
  CellRef out{};
};

CellRef attach(const Env &env, const CellRef owner, const char *dimension,
               const char *text) {
  const auto cell = env.arena.makeCell(text);
  zigzag::expectWritten(env.arena.link(
      owner, env.core.findOrMintDimension(dimension), DimVector::POS, cell));
  return cell;
}

/// One subject with a tag and a chain of two refs, so a path over d.ref reaches
/// exactly one cell and the shapes above all apply.
CellRef makeSubject(const Env &env) {
  const auto subject = env.arena.makeCell("subject");
  attach(env, subject, "d.tag", "red");
  const auto first = attach(env, subject, "d.ref", "r1");
  attach(env, first, "d.ref", "r2");
  return subject;
}

/// The program of one opcode over @p form: operands exactly as the VQL
/// compiler emits them, the handle as the handle cell itself.
Built build(const Env &env, const OpcodeKind kind, const Form form) {
  xanadu::vql::VQLEngine engine{env.core};
  for (const char *name : {"d.tag", "d.ref", "d.mark"})
    (void)engine.resolveDimension(name);

  CellRef handle{};
  if (kind == OpcodeKind::ApplyPath) {
    xanadu::vql::Parser parser(form == Form::PathStep ? "/+d.ref/+d.ref"
                                                      : "/+d.ref");
    const auto steps = xanadu::vql::classifyFunctorPath(
        std::get<xanadu::vql::PathExpression>(parser.parseQuery().expr));
    EXPECT_TRUE(steps.has_value());
    const auto path = zigzag::vortex::mintPath(
        env.core, zigzag::vortex::ensurePathDimensions(env.core), *steps, 8);
    EXPECT_TRUE(path.has_value());
    handle = path.value_or(zigzag::noCell);
  } else {
    const auto made = engine.tryExecute(shapeScript(kind, form));
    EXPECT_TRUE(made.has_value());
    handle = made && made->size() == 1 ? made->front() : zigzag::noCell;
  }
  Built built;
  built.subject = makeSubject(env);
  built.op      = env.vm.mintOpcode(kind);
  built.out     = env.arena.makeCell();
  env.core.bindInput(built.op, built.subject);
  env.core.bindInput(built.op, handle);
  const std::vector<std::int64_t> limits =
      kind == OpcodeKind::ApplyPath ? std::vector<std::int64_t>{8}
                                    : std::vector<std::int64_t>{16, 4, 8};
  for (const auto limit : limits)
    env.core.bindInput(built.op, env.arena.makeScalarCell(limit));
  env.core.bindOutput(built.op, built.out);
  return built;
}

/// A closure whose body is @p kind over a subject the call supplies and the
/// operands @p inputs after it (the first, the subject, is replaced). The body
/// names the handle it is given, so holding the closure is what copies the
/// shape or path into its image.
CellRef closureOverOpcode(const Env &env, const OpcodeKind kind,
                          const std::vector<CellRef> &inputs) {
  // ShapeHolds tests one candidate; the other three take a stream.
  const auto port    = kind == OpcodeKind::ShapeHolds ? FramePortKind::Cell
                                                      : FramePortKind::Stream;
  const auto subject = env.arena.makeCell("applied subject");
  const auto answer  = env.arena.makeCell("answer");
  const auto body    = env.vm.mintOpcode(kind);
  env.core.bindInput(body, subject);
  for (std::size_t at = 1; at < inputs.size(); ++at)
    env.core.bindInput(body, inputs[at]);
  env.core.bindOutput(body, answer);
  const auto ret = env.vm.mintOpcode(OpcodeKind::ReturnFrame);
  zigzag::expectWritten(
      env.arena.link(body, env.core.dims().spin, DimVector::POS, ret));
  const auto frame = env.vm.makeFrameDescriptor(
      FrameDescriptorSpec{.entry         = body,
                          .locals        = {subject, answer},
                          .argumentPorts = {{subject, port}},
                          .resultPorts   = {{answer, port}}});
  EXPECT_TRUE(frame.has_value());
  env.core.bindInput(ret, frame.value());
  const auto descriptor = env.vm.makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor = frame.value(),
                            .maxFormalCount  = 1,
                            .frameInputs = {{ClosureInputSource::Applied, 0}}});
  EXPECT_TRUE(descriptor.has_value());
  const auto value = env.vm.makeClosureValue(descriptor.value(), {});
  EXPECT_TRUE(value.has_value());
  return value.value();
}

Built buildHeld(const Env &env, const OpcodeKind kind, const Form form) {
  const auto direct = build(env, kind, form);
  const auto value = closureOverOpcode(env, kind, env.core.inputsOf(direct.op));
  const auto held  = std::optional<CellRef>{value};

  Built built;
  built.subject = direct.subject;
  built.out     = env.arena.makeCell();
  built.op      = env.vm.mintOpcode(OpcodeKind::ApplyClosure);
  env.core.bindInput(built.op, held.value());
  env.core.bindInput(built.op,
                     env.arena.makeScalarCell(
                         static_cast<std::int64_t>(ClosureCallMode::Explicit)));
  env.core.bindInput(built.op, env.arena.makeCell("context"));
  env.core.bindInput(built.op, env.arena.makeScalarCell(std::int64_t{1}));
  env.core.bindInput(built.op, env.arena.makeCell(""));
  env.core.bindInput(built.op, built.subject);
  env.core.bindOutput(built.op, built.out);
  return built;
}

/// A way to build the program of one opcode, and where its subject is among
/// the instruction's operands.
struct Flavor {
  Built (*make)(const Env &, OpcodeKind, Form);
  std::size_t subjectAt;
};
constexpr Flavor bare{build, 0};
constexpr Flavor inClosure{buildHeld, 5};

/// Every link of what @p start reaches, as text.
std::vector<std::string> describe(const ArenaManifold &arena,
                                  const std::vector<CellRef> &start) {
  std::set<CellRef> seen(start.begin(), start.end());
  std::vector<CellRef> frontier = start;
  std::vector<std::string> lines;
  for (std::size_t visit = 0; visit < frontier.size(); ++visit) {
    const CellRef cell = frontier[visit];
    for (const auto &link : arena.dimensionsOf(cell))
      for (const auto direction : {DimVector::POS, DimVector::NEG}) {
        const auto neighbour = link.neighbor(direction);
        if (!neighbour) continue;
        lines.push_back(arena.textOf(cell) + " " + arena.textOf(link.dim) +
                        (direction == DimVector::POS ? " + " : " - ") +
                        arena.textOf(*neighbour));
        if (seen.insert(*neighbour).second) frontier.push_back(*neighbour);
      }
  }
  std::ranges::sort(lines);
  return lines;
}

/// Runs @p op on a machine of its own (a stream opcode takes the one stream
/// cursor) and reports what is observable: the verdict, the texts of the
/// result cells, and the links of the subject and of the results.
std::vector<std::string> runAndObserve(const Env &env, const CellRef op,
                                       const std::size_t subjectAt = 0) {
  const auto inputs  = env.core.inputsOf(op);
  const auto outputs = env.core.outputsOf(op);
  EXPECT_GT(inputs.size(), subjectAt);
  EXPECT_EQ(outputs.size(), 1U);
  VortexVM machine{env.core};
  const auto result = machine.run(machine.spawnCursor(op, "handle-run"), 10000);
  std::vector<std::string> seen;
  seen.push_back(result.success ? "ok" : "refused: " + result.errorMessage);
  std::vector<CellRef> roots{inputs.at(subjectAt)};
  for (const auto cell : machine.resultCells(outputs.front())) {
    seen.push_back("result " + env.arena.textOf(cell));
    roots.push_back(cell);
  }
  for (const auto &line : describe(env.arena, roots)) seen.push_back(line);
  return seen;
}

constexpr OpcodeKind kinds[] = {OpcodeKind::ApplyPath, OpcodeKind::ShapeHolds,
                                OpcodeKind::ApplyShape,
                                OpcodeKind::ShapeProject};
constexpr Form forms[]       = {Form::Plain, Form::Nested, Form::PathStep};

std::string label(const OpcodeKind kind, const Form form) {
  return std::string{opcodeInfo(kind).identifier} + "/" +
         std::to_string(static_cast<int>(form));
}

std::vector<std::string> runLive(const OpcodeKind kind, const Form form,
                                 const Flavor flavor = bare) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  const Env env{arena, core, vm};
  return runAndObserve(env, flavor.make(env, kind, form).op, flavor.subjectAt);
}

/// Runs the entry of a saved store in a fresh arena over it.
std::vector<std::string> runReloaded(xanadu::Store &reloaded,
                                     const std::optional<CellRef> entry,
                                     const std::size_t subjectAt) {
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  const auto start =
      entry ? entry
            : arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!start) return {"no entry"};
  return runAndObserve(Env{arena, core, vm}, *start, subjectAt);
}

std::vector<std::string> runExported(const OpcodeKind kind, const Form form,
                                     const Flavor flavor = bare) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    ArenaManifold arena;
    VortexCore core{arena};
    VortexVM vm{core};
    const Env env{arena, core, vm};
    const auto built = flavor.make(env, kind, form);
    zigzag::expectWritten(
        arena.link(core.home(), core.dims().spin, DimVector::POS, built.op));
    xanadu::Store store(scroll);
    static_cast<void>(
        exportProgram(core, vm, std::vector<CellRef>{built.op}, store));
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  return runReloaded(reloaded, std::nullopt, flavor.subjectAt);
}

std::vector<std::string> runPromoted(const OpcodeKind kind, const Form form,
                                     const Flavor flavor = bare) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  CellRef entry{};
  {
    xanadu::Store store(scroll);
    const auto genesis = store.sliceGenesis({});
    const auto base    = store.rebuildManifold(genesis);
    VortexHost host(&base);
    auto &ctx = host.primaryContext();
    const auto built =
        flavor.make(Env{ctx.arena, ctx.core, ctx.vm}, kind, form);
    const auto promoted = host.promoteAndAttachToStore(
        built.op, zigzag::noCell, "d.spin", DimVector::POS, store, genesis);
    EXPECT_TRUE(promoted.has_value())
        << (promoted ? "" : "promoteAndAttachToStore refused");
    if (!promoted) return {"promote refused"};
    entry = promoted->cells.front();
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  return runReloaded(reloaded, entry, flavor.subjectAt);
}

class HandleExportRunTest : public testing::TestWithParam<OpcodeKind> {};

// An exported program runs after a reload exactly as it ran where it was built.
// A shape made by a query carries the release epoch of the session that made
// it; the reloaded handle is a cell of the base, which is fresh by definition
// (ArenaManifold::freshness, section 18 of the design note), so nothing
// refuses it as released.
TEST_P(HandleExportRunTest, AnExportedProgramRunsAsBuiltAfterReload) {
  const auto kind = GetParam();
  for (const auto form : forms) {
    if (kind == OpcodeKind::ShapeProject && form == Form::PathStep) continue;
    SCOPED_TRACE(label(kind, form));
    const auto live = runLive(kind, form);
    ASSERT_EQ(live.front(), "ok") << "the program must run where it was built";
    EXPECT_EQ(runExported(kind, form), live);
  }
}

// Section 24: the same opcode in the body of a held closure runs as it does
// bare, live, after an export and a reload, and after a promote and a reload.
// The closure image carries the shape or path (and the boxes and nested shapes
// and path steps under it) by value, so nothing it names is the source's.
TEST_P(HandleExportRunTest, ACapturedHandleRunsAsBareLiveAndAfterBothRoads) {
  const auto kind = GetParam();
  for (const auto form : forms) {
    if (kind == OpcodeKind::ShapeProject && form == Form::PathStep) continue;
    SCOPED_TRACE(label(kind, form));
    const auto bareRun = runLive(kind, form);
    ASSERT_EQ(bareRun.front(), "ok");
    const auto held = runLive(kind, form, inClosure);
    ASSERT_EQ(held.front(), "ok") << held.front();
    // The closure answers what the opcode answers, and leaves the subject as
    // the opcode leaves it: only the result cells' own text can differ.
    EXPECT_EQ(held, bareRun);
    EXPECT_EQ(runExported(kind, form, inClosure), held);
    EXPECT_EQ(runPromoted(kind, form, inClosure), held);
  }
}

// The base is fresh by definition, a cell this arena made is not: a handle
// whose witness names another epoch than its cell's own (its number was
// released and reused) still refuses by name where it stands in an arena that
// made it. The same forged witness on a reloaded cell would be fresh, which is
// the point of the rule, so only the live half is asserted here; the reloaded
// half is the equality above.
TEST_P(HandleExportRunTest, AReleasedAndReusedHandleStillRefusesByName) {
  const auto kind = GetParam();
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  const Env env{arena, core, vm};
  const auto built  = build(env, kind, Form::Plain);
  const auto inputs = core.inputsOf(built.op);
  ASSERT_GE(inputs.size(), 2U);
  const auto dimension = core.findDimension(zigzag::vortex::viewEpochDimension);
  ASSERT_TRUE(dimension);
  const auto witness = arena.linked(inputs[1], *dimension, DimVector::POS);
  ASSERT_TRUE(witness) << "a handle this arena made carries a witness";
  EXPECT_EQ(runAndObserve(env, built.op).front(), "ok");
  ASSERT_TRUE(arena.setValueBits(*witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(runAndObserve(env, built.op).front(),
              HasSubstr("released and its number reused"));
}

// Promote files the dimensions the program carries onto the store's d.dims
// rank, so a fresh core over the reloaded store finds the shape and path
// dimensions by name and the promoted program runs as it did where it was built
// (section 21 of the design note).
TEST_P(HandleExportRunTest, APromotedProgramRunsAsBuiltAfterReload) {
  const auto kind = GetParam();
  for (const auto form : forms) {
    if (kind == OpcodeKind::ShapeProject && form == Form::PathStep) continue;
    SCOPED_TRACE(label(kind, form));
    const auto live = runLive(kind, form);
    ASSERT_EQ(live.front(), "ok");
    EXPECT_EQ(runPromoted(kind, form), live);
  }
}

TEST_P(HandleExportRunTest, AHandleTheProgramComputesRefusesExportByName) {
  const auto kind = GetParam();
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  const Env env{arena, core, vm};
  const auto built = build(env, kind, Form::Plain);
  // The handle operand becomes the output of a CellOfInt over a sum the
  // program computes, so it names a cell only in the session that ran it.
  const auto number = arena.makeScalarCell(std::int64_t{3});
  const auto summed = arena.makeCell();
  const auto add    = vm.mintOpcode(OpcodeKind::Add);
  core.bindInput(add, number);
  core.bindInput(add, number);
  core.bindOutput(add, summed);
  const auto toCell = vm.mintOpcode(OpcodeKind::CellOfInt);
  const auto fresh  = arena.makeCell();
  core.bindInput(toCell, summed);
  core.bindOutput(toCell, fresh);
  const auto inputs = core.inputsOf(built.op);
  ASSERT_GE(inputs.size(), 2U);
  const auto op = vm.mintOpcode(kind);
  core.bindInput(op, inputs[0]);
  core.bindInput(op, fresh);
  for (std::size_t at = 2; at < inputs.size(); ++at)
    core.bindInput(op, inputs[at]);
  core.bindOutput(op, arena.makeCell());
  zigzag::expectWritten(arena.link(add, core.dims().spin, false, toCell));
  zigzag::expectWritten(arena.link(toCell, core.dims().spin, false, op));

  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  xanadu::Store store(scroll);
  EXPECT_THAT(
      [&] {
        static_cast<void>(
            exportProgram(core, vm, std::vector<CellRef>{add}, store));
      },
      testing::ThrowsMessage<std::runtime_error>(
          testing::AllOf(HasSubstr("cannot export " +
                                   std::string{opcodeInfo(kind).identifier}),
                         HasSubstr("its handle is computed"))));
}

// CopyCellRefs carries the reference its input held, so a handle that reaches
// the opcode through copies of a CellOfInt's output still names a cell only in
// the session that ran it. The copies are minted last first, so the walk can
// meet a copy before the one that feeds it.
TEST_P(HandleExportRunTest,
       AComputedHandleCopiedThroughCopyCellRefsRefusesExportByName) {
  const auto kind = GetParam();
  for (const std::size_t hops : {1U, 3U}) {
    SCOPED_TRACE(std::to_string(hops) + " CopyCellRefs");
    ArenaManifold arena;
    VortexCore core{arena};
    VortexVM vm{core};
    const Env env{arena, core, vm};
    const auto built  = build(env, kind, Form::Plain);
    const auto number = arena.makeScalarCell(std::int64_t{3});
    const auto summed = arena.makeCell();
    const auto add    = vm.mintOpcode(OpcodeKind::Add);
    core.bindInput(add, number);
    core.bindInput(add, number);
    core.bindOutput(add, summed);
    const auto toCell = vm.mintOpcode(OpcodeKind::CellOfInt);
    const auto fresh  = arena.makeCell();
    core.bindInput(toCell, summed);
    core.bindOutput(toCell, fresh);
    std::vector<CellRef> copies(hops);
    for (std::size_t at = hops; at-- > 0;)
      copies[at] = vm.mintOpcode(OpcodeKind::CopyCellRefs);
    CellRef carried  = fresh;
    CellRef previous = toCell;
    for (const auto copy : copies) {
      const auto target = arena.makeCell();
      core.bindInput(copy, carried);
      core.bindOutput(copy, target);
      zigzag::expectWritten(
          arena.link(previous, core.dims().spin, false, copy));
      carried  = target;
      previous = copy;
    }
    const auto inputs = core.inputsOf(built.op);
    ASSERT_GE(inputs.size(), 2U);
    const auto op = vm.mintOpcode(kind);
    core.bindInput(op, inputs[0]);
    core.bindInput(op, carried);
    for (std::size_t at = 2; at < inputs.size(); ++at)
      core.bindInput(op, inputs[at]);
    core.bindOutput(op, arena.makeCell());
    zigzag::expectWritten(arena.link(add, core.dims().spin, false, toCell));
    zigzag::expectWritten(arena.link(previous, core.dims().spin, false, op));

    TempDir temporary;
    auto scroll = std::make_shared<xanadu::UserPermascroll>(
        xanadu::UserPermascroll::Config{.storageDir =
                                            temporary.path / "scroll"});
    xanadu::Store store(scroll);
    EXPECT_THAT(
        [&] {
          static_cast<void>(
              exportProgram(core, vm, std::vector<CellRef>{add}, store));
        },
        testing::ThrowsMessage<std::runtime_error>(
            testing::AllOf(HasSubstr("cannot export " +
                                     std::string{opcodeInfo(kind).identifier}),
                           HasSubstr("its handle is computed"))));
  }
}

// A dimension is a cell on the d.dims rank, named once. Two programs promoted
// into one store (each built over the store as it was before the other, as two
// sessions would) both carry the shape dimensions; the second finds them on the
// rank by name, as genesis does, and files nothing again.
TEST(PromotedDimensionsTest, PromotingTwiceIntoOneStoreFilesEachDimensionOnce) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  xanadu::Store store(scroll);
  const auto genesis = store.sliceGenesis({});
  const auto base    = store.rebuildManifold(genesis);
  auto version       = genesis;
  for (int session = 0; session < 2; ++session) {
    VortexHost host(&base);
    auto &ctx           = host.primaryContext();
    const auto built    = build(Env{ctx.arena, ctx.core, ctx.vm},
                                OpcodeKind::ApplyShape, Form::Nested);
    const auto promoted = host.promoteAndAttachToStore(
        built.op, zigzag::noCell, "d.spin", DimVector::POS, store, version);
    ASSERT_TRUE(promoted.has_value());
    version = promoted->version;
  }
  const auto manifold = store.rebuildManifold(version);
  ASSERT_TRUE(store.homeCell() && store.dimsDimension());
  std::multiset<std::string> names;
  for (const auto cell :
       zigzag::rank(manifold, *store.homeCell(), *store.dimsDimension()))
    names.insert(manifold.textOf(cell, store));
  EXPECT_GT(names.count(std::string{zigzag::vortex::viewEpochDimension}), 0U)
      << "the shape's dimensions are on the rank";
  for (const auto &name : names)
    EXPECT_EQ(names.count(name), 1U) << name << " is on the rank twice";
}

INSTANTIATE_TEST_SUITE_P(TheFourHandleOpcodes, HandleExportRunTest,
                         testing::ValuesIn(kinds),
                         [](const testing::TestParamInfo<OpcodeKind> &info) {
                           return std::string{
                               opcodeInfo(info.param).identifier};
                         });

} // namespace
