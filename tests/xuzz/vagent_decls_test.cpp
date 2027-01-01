// M0 declaration lowering tests (design/vagent-actor-executor.md §8):
// the DeclKind disposition table, module/symbol/clause emission, the
// +d.dirs/+d.agents agent path, +d.holder dispatch ownership, the
// $-reserved seeds and the executor dim filing.

#include "common/xanadu/vagent/decls.hpp"

#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "common/xanadu/vagent/executor.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/inlang_program.hpp"
#include "common/xanadu/vagent/inlang_stage.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"
#include "common/xanadu/vagent/step_marks.hpp"
#include "common/xanadu/vagent/term_args.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::noCell;
using zigzag::Posward;
namespace abi = zigzag::vortex::abi;

struct DeclHarness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};

  std::expected<LoweredImage, std::vector<Diagnostic>>
  lower(std::string_view source) {
    auto artifacts = compileArtifacts(source);
    if (!artifacts) return std::unexpected(artifacts.error());
    auto image = lowerProgram(artifacts->program, core, vm, {},
                              &artifacts->expansion, &artifacts->fragmentInfo);
    if (image) table = image->declarations;
    return image;
  }

  /// The last lowered program's declaration table.
  CellRef table{noCell};
  [[nodiscard]] std::vector<CellRef> declarations() const {
    std::vector<CellRef> out;
    if (const auto decl = core.findDimension(declarationDimensionName))
      for (const auto member : zigzag::rankAfter(arena, table, *decl))
        out.push_back(member);
    return out;
  }

  std::vector<CellRef> rank(CellRef cell, DimRef dim) const {
    std::vector<CellRef> out;
    for (const auto member : zigzag::rankAfter(arena, cell, dim))
      out.push_back(member);
    return out;
  }
  std::optional<CellRef> named(CellRef owner, DimRef dim,
                               std::string_view name) const {
    for (const auto member : rank(owner, dim))
      if (arena.textOf(member) == name) return member;
    return std::nullopt;
  }
};

TEST(VagentDeclsTest, DispositionTableDisposesEveryDeclKind) {
  const DeclKind kinds[] = {
      DeclKind::Event,     DeclKind::Record,      DeclKind::Predicate,
      DeclKind::Question,  DeclKind::Capacity,    DeclKind::Skill,
      DeclKind::Behavior,  DeclKind::Agent,       DeclKind::Goal,
      DeclKind::Plan,      DeclKind::Method,      DeclKind::Answer,
      DeclKind::Handler,   DeclKind::Field,       DeclKind::Uses,
      DeclKind::Install,   DeclKind::BehaviorUse, DeclKind::Belief,
      DeclKind::Lifecycle,
  };
  ASSERT_EQ(std::size(kinds), 19U);
  int lowers = 0, stubs = 0, refuses = 0;
  for (const auto kind : kinds) switch (declDisposition(kind)) {
    case DeclDisposition::Lower:
      ++lowers;
      break;
    case DeclDisposition::Stub:
      ++stubs;
      break;
    case DeclDisposition::Refuse:
      ++refuses;
      break;
    }
  EXPECT_EQ(lowers, 18);
  EXPECT_EQ(stubs, 1);
  EXPECT_EQ(refuses, 0);

  EXPECT_EQ(declDisposition(DeclKind::Agent), DeclDisposition::Lower);
  EXPECT_EQ(declDisposition(DeclKind::Handler), DeclDisposition::Lower);
  EXPECT_EQ(declDisposition(DeclKind::Field), DeclDisposition::Lower);
  EXPECT_EQ(declDisposition(DeclKind::Uses), DeclDisposition::Lower);
  EXPECT_EQ(declDisposition(DeclKind::Install), DeclDisposition::Lower);
  EXPECT_EQ(declDisposition(DeclKind::BehaviorUse), DeclDisposition::Lower);
}

TEST(VagentDeclsTest, AgentImageAssembles) {
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    event Tick
    agent A {
      goal Reach(target: Int) perform
      plan direct for Reach(?target) { }
      on Tick { }
      def value(): Int { 1 }
    }
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  const auto &dims = h.core.dims();

  EXPECT_EQ(image->programRoot, h.core.home());
  ASSERT_NE(image->agentCell, noCell);
  ASSERT_NE(image->declarations, noCell);

  // The declaration table's content is the module path; lowering links
  // nothing to home — no module on +d.stdlib, no directory on +d.dirs.
  EXPECT_EQ(h.arena.textOf(image->declarations), "demo");
  EXPECT_EQ(image->path, "demo");
  EXPECT_TRUE(h.rank(image->programRoot, dims.stdlib).empty());
  const auto dirs   = h.core.findOrMintDimension("d.dirs");
  const auto holder = h.core.findOrMintDimension("d.holder");
  EXPECT_TRUE(h.rank(image->programRoot, dirs).empty());
  // The table names its agent the way an owned symbol does.
  const auto tableHolder = h.arena.linked(image->declarations, holder, Posward);
  ASSERT_TRUE(tableHolder.has_value());
  EXPECT_EQ(h.arena.handleTarget(*tableHolder), image->agentCell);

  // Declared symbols on the table's +d.decl rank, not the variable rank.
  const auto decl  = declarationDim(h.core);
  const auto reach = h.named(image->declarations, decl, "Reach");
  const auto tick  = h.named(image->declarations, decl, "Tick");
  const auto value = h.named(image->declarations, decl, "value");
  ASSERT_TRUE(reach.has_value());
  ASSERT_TRUE(tick.has_value());
  ASSERT_TRUE(value.has_value());
  EXPECT_FALSE(h.named(image->declarations, dims.vars, "Reach").has_value());
  EXPECT_FALSE(h.named(image->declarations, dims.vars, "Tick").has_value());
  EXPECT_FALSE(h.named(image->declarations, dims.vars, "value").has_value());

  // Goal/event symbols carry +d.holder → a reference cell naming the
  // agent (one link per cell per dim means the agent's
  // -d.holder slot could only ever pair one symbol).
  const auto holderOf = [&](CellRef sym) {
    const auto cell = h.arena.linked(sym, holder, Posward);
    return cell ? h.arena.handleTarget(*cell) : std::nullopt;
  };
  EXPECT_EQ(holderOf(*reach), image->agentCell);
  EXPECT_EQ(holderOf(*tick), image->agentCell);

  // The plan clause: +d.name/+d.grab/+d.spin on the goal's +d.clause
  // rank — the graftPlan shape — with declared body-head names.
  const auto planClauses = h.rank(*reach, dims.clause);
  ASSERT_EQ(planClauses.size(), 1U);
  const auto clause   = planClauses.front();
  const auto nameCell = h.arena.linked(clause, dims.name, Posward);
  ASSERT_TRUE(nameCell.has_value());
  EXPECT_EQ(h.arena.textOf(*nameCell), "direct");
  const auto guard = h.arena.linked(clause, dims.grab, Posward);
  const auto body  = h.arena.linked(clause, dims.spin, Posward);
  ASSERT_TRUE(guard.has_value());
  ASSERT_TRUE(body.has_value());
  const auto bodyName = h.arena.linked(*body, dims.name, Posward);
  ASSERT_TRUE(bodyName.has_value());
  EXPECT_EQ(h.arena.textOf(*bodyName), "decl:demo:direct:body");
  EXPECT_TRUE(
      h.arena.linked(*body, h.core.findOrMintDimension("d.entry"), Posward)
          .has_value());

  // The handler clause lands on the event symbol the same way.
  const auto onClauses = h.rank(*tick, dims.clause);
  ASSERT_EQ(onClauses.size(), 1U);
  const auto onName = h.arena.linked(onClauses.front(), dims.name, Posward);
  ASSERT_TRUE(onName.has_value());
  EXPECT_EQ(h.arena.textOf(*onName), "on:Tick");

  // `def` lowers a callable: the symbol's +d.values names its head.
  EXPECT_TRUE(h.arena.linked(*value, dims.values, Posward).has_value());

  // $-reserved seeds are claimed on the agent cell.
  for (const auto seed : {"$turn", "$step", "$stats"})
    EXPECT_TRUE(
        varsRecord(h.arena, h.core, image->agentCell, seed, false).has_value())
        << seed;

  // Bodies emitted ops — the image record exists.
  EXPECT_NE(image->imageRecord, noCell);
}

TEST(VagentDeclsTest, PositionalCtorPatternsSeeForwardDeclarations) {
  // The record is declared AFTER the agent whose `def` destructures
  // it positionally — the lowerer's ctor-params pre-pass must collect
  // declarations before the member walk or this body would refuse.
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    agent A {
      def pick(): Int {
        match Point{x: 1, y: 2} with {
          Point(?a, ?b) => { a * 10 + b }
          _ => { 0 }
        }
      }
    }
    record Point { x: Int, y: Int }
  )");
  ASSERT_TRUE(image.has_value());
}

TEST(VagentDeclsTest, StubKindsMintSymbolsAndRecord) {
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    record S { f: Int }
    question q(x: Int): Int
    predicate reading(v: Int)
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  // `q` lowers — the symbol and signature are its whole image; `S`
  // lowers for its field schema. Nothing here defers to a stub.
  EXPECT_THAT(image->stubbed, ::testing::Not(::testing::Contains("q")));
  EXPECT_THAT(image->stubbed, ::testing::Not(::testing::Contains("S")));
  const auto decl = declarationDim(h.core);
  EXPECT_TRUE(h.named(image->declarations, decl, "S").has_value());
  EXPECT_TRUE(h.named(image->declarations, decl, "q").has_value());
  EXPECT_TRUE(h.named(image->declarations, decl, "reading").has_value());
}

TEST(VagentDeclsTest, BeliefMembersMintCreationFactsIntoTheBank) {
  DeclHarness h;
  const auto image = h.lower("module demo\n"
                             "predicate level(value: Int)\n"
                             "predicate pair(a: Int, b: Int)\n"
                             "agent A {\n"
                             "  believe level(5)\n"
                             "  believe pair(3, 4)\n"
                             "}");
  ASSERT_TRUE(image.has_value());
  if (!image) return;

  const auto &dims     = h.core.dims();
  const auto beliefDim = h.core.findOrMintDimension("d.belief");
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  // Each member's predicate bank hangs off the agent's +d.belief rank.
  const auto level = h.named(image->agentCell, beliefDim, "level");
  const auto pair  = h.named(image->agentCell, beliefDim, "pair");
  ASSERT_TRUE(level.has_value());
  ASSERT_TRUE(pair.has_value());

  // One clause apiece — +d.grab holds the marshaled ground term.
  const auto clauses = h.rank(*level, dims.clause);
  ASSERT_EQ(clauses.size(), 1u);
  const auto term = h.arena.linked(clauses.front(), dims.grab, Posward);
  ASSERT_TRUE(term.has_value());
  EXPECT_EQ(h.arena.textOf(*term), "level");
  const auto args = termArgs(h.core, *term);
  ASSERT_EQ(args.size(), 1u);
  EXPECT_EQ(h.arena.textOf(args[0].value), "5");

  // +d.source records creation provenance: peer=self, turn=0.
  const auto source = h.arena.linked(
      clauses.front(), h.core.findOrMintDimension("d.source"), Posward);
  ASSERT_TRUE(source.has_value());
  const auto peer = varsRecord(h.arena, h.core, *source, "peer", false);
  ASSERT_TRUE(peer.has_value());
  // peer=self rides as scalar content — an edge could not be shared
  // across clauses sourced from the same agent.
  const auto peerCell = h.arena.linked(*peer, dims.values, Posward);
  ASSERT_TRUE(peerCell.has_value());
  EXPECT_EQ(referentOf(h.arena, *peerCell), std::optional{image->agentCell});
  const auto turn = varsRecord(h.arena, h.core, *source, "turn", false);
  ASSERT_TRUE(turn.has_value());
  const auto turnCell = h.arena.linked(*turn, dims.values, Posward);
  ASSERT_TRUE(turnCell.has_value());
  EXPECT_EQ(h.arena.asInt64(*turnCell), std::optional<std::int64_t>{0});
}

TEST(VagentDeclsTest, CompositionDirectivesRefuse) {
  DeclHarness h;
  const auto image = h.lower("agent A { uses B }");
  ASSERT_FALSE(image.has_value());
  EXPECT_FALSE(image.error().empty());
}

TEST(VagentDeclsTest, ExecutorDimensionsFileWithTheAgentSet) {
  for (const auto name :
       {"d.agents", "d.dirs", "d.seen", "d.evidence", "d.verb", "d.holder"})
    EXPECT_TRUE(std::ranges::find(kAgentDimensionNames, name) !=
                std::ranges::end(kAgentDimensionNames))
        << name;
}

TEST(VagentDeclsTest, RefusedBodiesStillMintNamedHeads) {
  DeclHarness h;
  // `emit` is an agent statement kind the scalar Emitter refuses —
  // the head and its declared name still land, over a stub graph.
  auto image = h.lower(R"(
    module demo
    event Tick
    event Seen { v: Int }
    agent A { on Tick { emit Seen{v: 1} } }
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  const auto &dims = h.core.dims();
  const auto tick =
      h.named(image->declarations, declarationDim(h.core), "Tick");
  ASSERT_TRUE(tick.has_value());
  const auto clauses = h.rank(*tick, dims.clause);
  ASSERT_EQ(clauses.size(), 1U);
  const auto body = h.arena.linked(clauses.front(), dims.spin, Posward);
  ASSERT_TRUE(body.has_value());
  const auto bodyName = h.arena.linked(*body, dims.name, Posward);
  ASSERT_TRUE(bodyName.has_value());
  EXPECT_EQ(h.arena.textOf(*bodyName), "decl:demo:on:Tick:body");
}

TEST(VagentDeclsTest, LoweringWritesNoRecordOnHome) {
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    agent A { def f(): Int { 1 + 2 } }
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  // The image records are the runner's to file on an image of the
  // module (module.hpp); lowering files the op record on its own table.
  for (const auto key : {"imageRecord", "imageExtent", "ownModule"})
    EXPECT_FALSE(
        varsRecord(h.arena, h.core, image->programRoot, key, false).has_value())
        << key;
  const auto onTable =
      varsRecord(h.arena, h.core, image->declarations, "imageRecord", false);
  ASSERT_TRUE(onTable.has_value());
  const auto ref = h.arena.linked(*onTable, h.core.dims().values, Posward);
  ASSERT_TRUE(ref.has_value());
  EXPECT_EQ(h.arena.handleTarget(*ref), std::optional{image->imageRecord});
}

TEST(VagentDeclsTest, TheRegistrationFilesTheDurableRoots) {
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    agent A { def f(): Int { 1 + 2 } }
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  const auto registered = registerInPlace(h.core, *image);
  ASSERT_TRUE(registered) << registered.error();
  // Genesis on a rebuilt context has no LoweredImage — the band it
  // binds comes back through these program-side records.
  const auto recRef =
      varsRecord(h.arena, h.core, image->programRoot, "imageRecord", false);
  ASSERT_TRUE(recRef.has_value());
  const auto refValue = h.arena.linked(*recRef, h.core.dims().values, Posward);
  ASSERT_TRUE(refValue.has_value());
  // A cell edge, not an Int64: the ref rides promote to the image
  // record's persistent twin.
  EXPECT_EQ(*refValue, image->imageRecord);
  EXPECT_EQ(registered->imageRecord, image->imageRecord);
  EXPECT_EQ(ownModuleOf(h.arena, h.core, image->programRoot),
            std::optional{registered->module});
  EXPECT_EQ(ownDeclarations(h.arena, h.core, image->programRoot),
            std::optional{image->declarations});
  const auto recExt =
      varsRecord(h.arena, h.core, image->programRoot, "imageExtent", false);
  ASSERT_TRUE(recExt.has_value());
  const auto extValue = h.arena.linked(*recExt, h.core.dims().values, Posward);
  ASSERT_TRUE(extValue.has_value());
  // Taken last, its own scalar counted.
  EXPECT_EQ(h.arena.asInt64(*extValue).value_or(-1),
            static_cast<std::int64_t>(registered->imageExtent));
  EXPECT_EQ(registered->imageExtent, h.arena.cellCount());
  // The agent heads a directory on home that the registration minted.
  const auto dirs   = h.core.findOrMintDimension("d.dirs");
  const auto agents = h.core.findOrMintDimension("d.agents");
  EXPECT_TRUE(registered->mintedDirectory);
  EXPECT_THAT(h.rank(image->programRoot, dirs),
              ::testing::ElementsAre(registered->directory));
  EXPECT_THAT(h.rank(registered->directory, agents),
              ::testing::ElementsAre(image->agentCell));

  // Teardown unlinks exactly what the registration wrote.
  unregisterAgentImage(h.arena, h.core, *registered);
  EXPECT_TRUE(h.rank(image->programRoot, dirs).empty());
  for (const auto key : {"imageRecord", "imageExtent", "ownModule"})
    EXPECT_FALSE(
        varsRecord(h.arena, h.core, image->programRoot, key, false).has_value())
        << key;
}

TEST(VagentDeclsTest, BindMintRecoversTheFiledLineage) {
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    agent A { def f(): Int { 1 + 2 } }
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  const auto registered = registerInPlace(h.core, *image);
  ASSERT_TRUE(registered) << registered.error();
  auto binds =
      mintMetaBindSet(h.arena, h.core, image->programRoot, image->agentCell);
  ASSERT_TRUE(binds.has_value());
  // §6.6's lineage — learn_*'s sideness gate and the genesis
  // comparand read the same record: the image's own root and its
  // band extent.
  ASSERT_TRUE(binds->lineage.has_value());
  EXPECT_EQ(binds->lineage->programRef, image->programRoot);
  EXPECT_EQ(binds->lineage->imageExtent, registered->imageExtent);
}

TEST(VagentDeclsTest, GapStubsFileUnderStubbedButDesignedOnesDoNot) {
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    event Done
    goal Work() perform
    agent A {
      plan p for Work { emit Done{} }
      def f(): Duration { 5s }
      def g(): Duration { 10s }
    }
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  // `Duration` literals type-check but the scalar lowering has no
  // `ExprKind::Duration` case — preflight's default refuses them, so the
  // gap stubs both f and g. The plan body's emit is a host verb: its
  // head stubs by design (+d.step carries the verbs), and the designed
  // shadow stays out of the audit.
  EXPECT_THAT(image->stubbed, ::testing::UnorderedElementsAre("f", "g"));
}

TEST(VagentDeclsTest, CapturingCodeLiteralEmitsInsideMemberBodies) {
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    agent A {
      var n: Int := 5
      def f(): Int { let c := code"n + 1"; 0 }
    }
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  // `n` is a state-side var binding — the env join gives the
  // literal's cap$0 alias its holder cell, so the body emits rather
  // than falling into the stub audit.
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());
}

TEST(VagentDeclsTest, FrameLocalReferenceEmitsInsideMemberBodies) {
  DeclHarness h;
  auto image = h.lower(R"(
    module demo
    import std:meta
    agent A {
      def f(): Int { let x := 5; let c := code"x + 1"; run(c) }
    }
  )");
  ASSERT_TRUE(image.has_value());
  if (!image) return;
  // `x` is a frame local of f's own body — expand mints cap$0 → x in
  // the literal's env, and the env join resolves it through the
  // per-literal frame-local overlay (the caller's own slot cell, read
  // live by the capture slot at run time). The run(c) tail keeps the
  // let alive past dead-code elimination so emit really exercises it.
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());
}

} // namespace

namespace {

// Every declaration of the image's table, with the clause spine members of each
// symbol's clauses — what the H9 role marks are asserted on.
std::vector<CellRef> spineMembers(const DeclHarness &h) {
  std::vector<CellRef> out;
  for (const auto sym : h.declarations())
    for (const auto clause :
         zigzag::rankAfter(h.arena, sym, h.core.dims().clause))
      for (const auto member :
           zigzag::rankAfter(h.arena, clause, h.core.dims().step))
        out.push_back(member);
  return out;
}

std::optional<CellRef> symbolNamed(const DeclHarness &h,
                                   std::string_view name) {
  for (const auto sym : h.declarations())
    if (h.arena.textOf(sym) == name) return sym;
  return std::nullopt;
}

// The compiler written in VAgent makes a module's declarations as well as its
// code (stdlib/program.vagent). What it makes must be what lowerProgram makes
// of the same source.
class VagentDeclsBothCompilersTest : public testing::Test {
protected:
  void SetUp() override {
    for (const std::string_view name : {"lexer", "exprparse"}) {
      std::ifstream file{
          std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
      const std::string source{std::istreambuf_iterator<char>{file}, {}};
      ASSERT_FALSE(source.empty()) << name;
      ASSERT_TRUE(driver.addModule(source)) << name;
    }
    auto binds = mintMetaBindSet(ctx.arena, ctx.core, ctx.core.home(),
                                 ctx.arena.makeCell("compiler"));
    ASSERT_TRUE(binds) << binds.error();
    meta.emplace(ctx.core, ctx.vm, *binds);
  }

  std::expected<LoweredImage, std::vector<std::string>>
  inVAgent(const std::string_view source) {
    const auto tree = driver.programCells(source);
    if (!tree) return std::unexpected(std::vector{tree.error()});
    if (const auto read = driver.readCode(*tree); !read)
      return std::unexpected(std::vector{read.error()});
    return compileInlangModule(ctx.arena, ctx.core, ctx.vm, *meta, *tree);
  }

  std::expected<LoweredImage, std::vector<std::string>>
  inCpp(const std::string_view source) {
    const auto why = [](const std::vector<Diagnostic> &found) {
      std::vector<std::string> out;
      for (const auto &one : found) out.push_back(one.detail);
      return out;
    };
    auto artifacts = compileArtifacts(source);
    if (!artifacts) return std::unexpected(why(artifacts.error()));
    auto image = lowerProgram(artifacts->program, ctx.core, ctx.vm, {},
                              &artifacts->expansion, &artifacts->fragmentInfo);
    if (!image) return std::unexpected(why(image.error()));
    return std::move(*image);
  }

  /// Everything a reader of @p image finds but the code itself: the table, its
  /// agent and symbols, and the module's exports.
  std::string shapeOf(const LoweredImage &image) {
    auto &arena       = ctx.arena;
    auto &core        = ctx.core;
    const auto &dims  = core.dims();
    const auto holder = core.findOrMintDimension("d.holder");
    std::string out   = std::format("module {}\n", image.path);
    out += std::format("table {}\n", arena.textOf(image.declarations));
    const auto owner = [&](const CellRef cell) {
      const auto named = arena.linked(cell, holder, Posward);
      return named && arena.handleTarget(*named) == image.agentCell
                 ? "the agent"
                 : "nobody";
    };
    out += std::format("held by {}\n", owner(image.declarations));
    const auto records = [&](const CellRef cell) {
      const auto along = core.findOrMintDimension("d.owner");
      for (const auto record :
           zigzag::rankAfter(arena, cell, recordKeyDim(core))) {
        const auto of    = arena.linked(record, along, Posward);
        const auto value = arena.linked(record, dims.values, Posward);
        out += std::format(
            "  {} = {} {}\n", arena.textOf(record),
            value && arena.asInt64(*value)
                ? std::to_string(*arena.asInt64(*value))
                : (value && arena.handleTarget(*value) ? "a cell" : "?"),
            of && arena.handleTarget(*of) == cell ? "" : "of another");
      }
    };
    records(image.declarations);
    out += std::format("agents {}\n", image.agents.size());
    const auto name = arena.linked(image.agentCell, dims.name, Posward);
    out += std::format("agent '{}' {}\n", arena.textOf(image.agentCell),
                       name ? arena.textOf(*name) : "?");
    records(image.agentCell);
    for (const auto symbol :
         zigzag::rankAfter(arena, image.declarations, declarationDim(core))) {
      const auto head = arena.linked(symbol, dims.values, Posward);
      const auto label =
          head ? arena.linked(*head, dims.name, Posward) : std::nullopt;
      out +=
          std::format("symbol {} held by {}, head {}\n", arena.textOf(symbol),
                      owner(symbol), label ? arena.textOf(*label) : "none");
    }
    out += std::format("symbols {}\n", image.symbols.size());
    for (const auto &path : image.imports)
      out += std::format("import {}\n", path);
    auto builder = agentModule(core, image);
    if (!builder) return out + builder.error().message;
    const auto built = builder->build();
    if (!built) return out + built.error().message;
    const auto along = abi::findModuleDimensions(core);
    ids.push_back(*abi::recordedModuleId(core, *along, built->module));
    const auto info = abi::readModuleInfo(ctx.vm, *along, built->module);
    if (!info) return out + info.error().message;
    for (const auto &each : info->exports) {
      const auto key = abi::keyName(each.key);
      out += std::format("export {} {}", key, static_cast<int>(each.kind));
      if (const auto signature = image.signatures.find(key);
          signature != image.signatures.end())
        out += " " + abi::signatureText(signature->second);
      for (const auto &payload : each.payloads)
        out += " " + payload.namespaceId;
      out += "\n";
    }
    return out;
  }

  /// What the def @p name of @p image's module gives once a runner has loaded
  /// it into a context of its own.
  std::optional<CellValue> callLoaded(const LoweredImage &image,
                                      const std::string_view name,
                                      const std::vector<CellValue> &arguments) {
    auto host = loadAgentImage(nullptr, nullptr, ctx.core, image);
    EXPECT_TRUE(host) << (host ? "" : host.error());
    if (!host) return std::nullopt;
    auto &core       = host->vm->core();
    auto &arena      = core.arena();
    const auto table = ownDeclarations(arena, core, core.home());
    const auto symbol =
        table ? declarationNamed(arena, core, *table, name) : std::nullopt;
    const auto head = symbol
                          ? arena.linked(*symbol, core.dims().values, Posward)
                          : std::nullopt;
    EXPECT_TRUE(head) << name;
    auto binds =
        mintMetaBindSet(arena, core, core.home(), host->registration.agent);
    EXPECT_TRUE(binds) << (binds ? "" : binds.error());
    if (!head || !binds) return std::nullopt;
    MetaRuntime loaded(core, *host->vm, *binds);
    const auto ran = loaded.runFragment(*head, arguments);
    EXPECT_EQ(ran.refusal, MetaRunOutcome::Refusal::None) << ran.detail;
    return ran.produced ? ran.result : std::nullopt;
  }

  /// The id of each module shapeOf() built.
  std::vector<abi::ModuleId> ids;
  StagedDriver driver;
  zigzag::vortex::WorkerContext &ctx{driver.context()};
  std::optional<MetaRuntime> meta;
};

constexpr std::string_view kPlainModule = R"(module demo:sums
import std:goal (tab, upto)
import std:zigzag as zz

agent Sums {
  def total(n: Int): Int { if n <= 0 then 0 else n + total(n - 1) }
  def word(s: Str): Str { s ? (tab(upto(" ")) | "") }
  def is_vowel(s: Str) { s == ("a" | "e" | "i" | "o" | "u") }
  def pair(n: Int, s: Str): (Int, Str) { (total(n), word(s)) }
  def both(n: Int, s: Str): Str {
    let (sum, first) := pair(n, s)
    first ++ "=" ++ int_to_str(sum)
  }
  def note(c: Cell, s: Str): () { zz.set_text(c, s) }
  def never() { fail }
}
)";

TEST_F(VagentDeclsBothCompilersTest, AModuleHasTheSameDeclarations) {
  const auto cpp = inCpp(kPlainModule);
  ASSERT_TRUE(cpp) << testing::PrintToString(cpp.error());
  const auto vagent = inVAgent(kPlainModule);
  ASSERT_TRUE(vagent) << testing::PrintToString(vagent.error());
  const auto shape = shapeOf(*cpp);
  EXPECT_THAT(shape, testing::HasSubstr("export both"));
  EXPECT_THAT(shape, testing::HasSubstr("$lineageShape"));
  EXPECT_EQ(shapeOf(*vagent), shape);
}

TEST_F(VagentDeclsBothCompilersTest, AModuleRunsOnceLoaded) {
  for (const bool cpp : {true, false}) {
    const auto image = cpp ? inCpp(kPlainModule) : inVAgent(kPlainModule);
    ASSERT_TRUE(image) << testing::PrintToString(image.error());
    EXPECT_EQ(
        callLoaded(*image, "both", {std::int64_t{4}, std::string{"one two"}}),
        CellValue{std::string{"one=10"}})
        << (cpp ? "C++" : "VAgent");
  }
}

TEST_F(VagentDeclsBothCompilersTest, AnAgentTakesItsTurn) {
  const auto image = inVAgent(kPlainModule);
  ASSERT_TRUE(image) << testing::PrintToString(image.error());
  const auto registered = registerInPlace(ctx.core, *image);
  ASSERT_TRUE(registered) << registered.error();
  zigzag::vortex::mesh::ActorExecution turn;
  turn.pid    = {"worker", "agent", 1, 1};
  turn.grant  = {.programRef      = "sha256:p",
                 .baseRef         = "sha256:b",
                 .maxInstructions = 100'000,
                 .maxCells        = 10'000};
  turn.cursor = ctx.vm.spawnCursor(ctx.vm.mintOpcode(OpcodeKind::Halt), "turn");
  VagentExecutor exec;
  ASSERT_TRUE(exec(turn, ctx));
  const auto record =
      varsRecord(ctx.arena, ctx.core, image->agentCell, "$turn", false);
  ASSERT_TRUE(record);
  const auto count = ctx.arena.linked(*record, ctx.core.dims().values, Posward);
  ASSERT_TRUE(count);
  EXPECT_EQ(ctx.arena.asInt64(*count), 1);
}

TEST_F(VagentDeclsBothCompilersTest, AnUnnamedModuleAndAnAgentWithoutDefs) {
  for (const std::string_view source :
       {"agent A { def one(): Int { 1 } }", "module empty\nagent A { }"}) {
    const auto cpp    = inCpp(source);
    const auto vagent = inVAgent(source);
    ASSERT_TRUE(cpp) << source;
    ASSERT_TRUE(vagent) << source << testing::PrintToString(vagent.error());
    EXPECT_EQ(shapeOf(*vagent), shapeOf(*cpp)) << source;
  }
}

// The stage compiles its own module, and what comes of that takes its place.
TEST_F(VagentDeclsBothCompilersTest, TheStageItCompiledDoesTheSame) {
  std::ifstream file{"apps/common/xanadu/vagent/stdlib/program.vagent"};
  const std::string source{std::istreambuf_iterator<char>{file}, {}};
  const auto cpp = inCpp(source);
  ASSERT_TRUE(cpp) << testing::PrintToString(cpp.error());
  const auto itself = inVAgent(source);
  ASSERT_TRUE(itself) << testing::PrintToString(itself.error());
  const auto shape = shapeOf(*cpp);
  EXPECT_EQ(shapeOf(*itself), shape);
  installInlangStage(ctx.arena, ctx.core, itself->path, itself->methods);
  const auto again = inVAgent(source);
  ASSERT_TRUE(again) << testing::PrintToString(again.error());
  EXPECT_EQ(shapeOf(*again), shape);
  // The two modules are the same one, to the last cell. C++ makes other code.
  ASSERT_EQ(ids.size(), 3U);
  EXPECT_EQ(ids[2], ids[1]);
}

// A template is gone once its calls are, and a code literal's head is no
// declaration.
TEST_F(VagentDeclsBothCompilersTest, TemplatesAreNoSymbols) {
  constexpr std::string_view source = R"(module shapes
import std:meta (run)
agent A {
  def twice(f: Code<Int>, n: Int): Int { splice f(splice f(n)) }
  def ran(c: Code<Int>): Int { run(c, [1]) }
  def both(n: Int): Int {
    let more := code"m: Int | m + n"
    twice(more, 1) * 100 + ran(more)
  }
}
)";
  const auto cpp                    = inCpp(source);
  ASSERT_TRUE(cpp) << testing::PrintToString(cpp.error());
  const auto vagent = inVAgent(source);
  ASSERT_TRUE(vagent) << testing::PrintToString(vagent.error());
  EXPECT_EQ(shapeOf(*vagent), shapeOf(*cpp));
  EXPECT_THAT(shapeOf(*vagent),
              testing::Not(testing::HasSubstr("export twice")));
  // An image is built once, and shapeOf has built the first.
  const auto other = inVAgent(source);
  ASSERT_TRUE(other) << testing::PrintToString(other.error());
  EXPECT_EQ(callLoaded(*other, "both", {std::int64_t{3}}),
            CellValue{std::int64_t{704}});
}

// A record is a symbol of its module that holds nothing, where it is written.
TEST_F(VagentDeclsBothCompilersTest, RecordsAreSymbols) {
  constexpr std::string_view source = R"(module shapes
record Point { x: Int, y: Int }
agent A {
  def swapped(n: Int): Int {
    match Point{y: n, x: 2} with { Point(a, b) => a * 10 + b }
  }
  def strict(n: Int): Int {
    let Point(a, 3) := Point{x: n, y: 4} else { fail }
    a
  }
}
record Named { name: Str, at: Point }
)";
  std::vector<std::string> shapes;
  for (const bool cpp : {true, false}) {
    const auto image = cpp ? inCpp(source) : inVAgent(source);
    const auto other = cpp ? inCpp(source) : inVAgent(source);
    ASSERT_TRUE(image) << testing::PrintToString(image.error());
    ASSERT_TRUE(other);
    shapes.push_back(shapeOf(*image));
    // A loaded module that C++ compiled reads no field of a record.
    if (!cpp)
      EXPECT_EQ(callLoaded(*other, "swapped", {std::int64_t{7}}),
                CellValue{std::int64_t{27}});
  }
  EXPECT_EQ(shapes[1], shapes[0]);
}

TEST_F(VagentDeclsBothCompilersTest, CallsOfAnotherModuleUnderAName) {
  constexpr std::string_view source = R"(module versions
import std:hypertime as h
import std:zigzag as cells
agent A {
  def main(): Str {
    let s := h.to_str(h.parent(@a1b2)) ++ h.to_str(h.branch(@a1b2, 2))
    for v in h.path(@a1b2) do { s := s ++ ";" ++ h.to_str(v) }
    if h.is_ancestor_of(@a1, @a1b2) then s := s ++ "!" else s := ""
    cells.text_of(cells.make_cell(s))
  }
}
)";
  for (const bool cpp : {true, false}) {
    const auto image = cpp ? inCpp(source) : inVAgent(source);
    ASSERT_TRUE(image) << testing::PrintToString(image.error());
    EXPECT_EQ(callLoaded(*image, "main", {}),
              CellValue{std::string{"a1b1a1b2b1;a1;a1b1;a1b2!"}})
        << (cpp ? "C++" : "VAgent");
  }
}

// What the types of a body rule out, both compilers refuse.
TEST_F(VagentDeclsBothCompilersTest, RefuseTheSameBodies) {
  const std::pair<std::string_view, std::string_view> cases[] = {
      {"let [a] := [1, 2]\na",
       "Refutable pattern in let binding requires else"},
      {"let [a] := [1, 2] else 7\na", "else clause in refutable let must"},
      {"let a := 5\nstatic (a + n)", "'static' operand reads 'n'"},
      {"for x in 5 do { x }\n1", "for-in requires a list, map or range"},
      {"for (k, v) in [1] do { k }\n1", "destructuring loop variables"},
      {"let x := none\n1", "none and an empty list require a local type"},
      {"for x in 1..2 do { x }\nx", "'x' is neither its own nor a def"},
      {"h.depth(5)", "std:hypertime.depth expects (MicroVersion)"},
  };
  for (const auto &[body, why] : cases) {
    const auto source = std::format(
        "module m\nimport std:hypertime as h\nagent A {{\ndef f(n: Int): "
        "Int {{\n{}\n}} }}",
        body);
    const auto cpp    = inCpp(source);
    const auto vagent = inVAgent(source);
    ASSERT_FALSE(cpp) << source;
    ASSERT_FALSE(vagent) << source;
    EXPECT_THAT(testing::PrintToString(vagent.error()), testing::HasSubstr(why))
        << source;
  }
}

// C++ takes a record no further than the def that makes it.
TEST_F(VagentDeclsBothCompilersTest, RecordsGoBetweenDefs) {
  const auto image = inVAgent(R"(module shapes
import std:hypertime as h
import std:zigzag as z
record Point { x: Int, y: Int }
record Line { from: Point, until: Point }
agent A {
  def point(n: Int): Point { Point{x: n, y: n + 1} }
  def sum(p: Point): Int { p.x + p.y }
  def main(n: Int): Str {
    let s := 0
    for p in [point(n), Point{x: 5, y: 6}] do { s := s + sum(p) }
    let Line(Point(a, _), end) := Line{from: point(1), until: point(8)} else { fail }
    let c := z.make_cell(h.to_str(@a1b2))
    int_to_str(s) ++ "," ++ int_to_str(a + end.y) ++ "," ++ z.text_of(c)
  }
}
)");
  ASSERT_TRUE(image) << testing::PrintToString(image.error());
  EXPECT_EQ(callLoaded(*image, "main", {std::int64_t{1}}),
            CellValue{std::string{"14,10,a1b2"}});
}

// What it has no lowering for it refuses by name, and never leaves out.
TEST_F(VagentDeclsBothCompilersTest, RefusesOtherDeclarationsByName) {
  const std::pair<std::string_view, std::string_view> cases[] = {
      {"module m\ncapacity C { def f(n: Int): Int }\nagent A { }",
       "2:1: program.vagent has no lowering for capacity 'C'"},
      {"module m\nagent A { goal G() perform }\nagent B { goal G() perform }",
       "2:11: duplicate symbol 'G'"},
      {"module m\nevent T { n: Int }\nagent A { on T{n: 1} { } }",
       "3:11: program.vagent has no lowering for a pattern for the event in "
       "'on T'"},
      {"module m\nagent A { on T { } }", "2:11: unknown handled event 'T'"},
      {"module m\nagent A { }\nagent A { }",
       "3:1: program.vagent has no lowering for a second agent 'A'"},
      {"module m", "a module without an agent"},
      {"module m\nagent A { def f(n: Int): Int requires n > 0 { n } }",
       "2:11: program.vagent has no lowering for a contract on 'f'"},
      {"module m\nagent A { effect def f(): () { () } }",
       "2:11: program.vagent has no lowering for effect def 'f'"},
      {"module m\nrecord P { x: Int }\nrecord P { y: Int }\nagent A { }",
       "2:1: program.vagent has no lowering for a second record 'P'"},
      {"module m\nrecord P { x: Int, x: Int }\nagent A { }",
       "2:12: duplicate parameter/field 'x'"},
      {"module m\nrecord P { x: [Nope] }\nagent A { }",
       "2:12: unknown type 'Nope'"},
      {"module m\nagent A { def f(n: P): Int { 1 } }",
       "2:17: unknown type 'P'"},
      {"module m\nagent A { def f(n: Int, n: Int): Int { 1 } }",
       "2:17: duplicate parameter/field 'n'"},
      {"module m\nagent A { def f(): Nope { fail } }",
       "2:11: unknown type 'Nope'"},
      {"module m\nrecord P { x: Int }\nagent A { def f(): Int { P{}.x } }",
       "3:26: f: missing record field 'x'"},
      {"module m\nrecord P { x: Int }\nagent A { def f(): Int { P{x: \"a\"}.x "
       "} }",
       "record field 'x' expects Int, got Str"},
      {"module m\nrecord P { x: Int }\nagent A { def f(): Int { P{x: 1}.y } }",
       "unknown field 'y'"},
      {"module m\nagent A { def g(): Int { 1 }\n def f(): Int { g() else 2 } }",
       "effect recovery belongs only to a plan effect suspension statement"},
  };
  for (const auto &[source, why] : cases) {
    const auto image = inVAgent(source);
    ASSERT_FALSE(image) << source;
    EXPECT_THAT(testing::PrintToString(image.error()), testing::HasSubstr(why))
        << source;
  }
}

} // namespace

TEST(VagentDeclsTest, HostStepsMarkTheirVerbAsADimension) {
  DeclHarness h;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "predicate fact(v: Int)\n"
                             "agent A { on Tick { tell parent fact(1) } }");
  ASSERT_TRUE(image.has_value());
  const auto marks = StepMarks::resolve(h.core);
  std::vector<HostVerb> verbs;
  for (const auto member : spineMembers(h))
    if (const auto verb = marks.verbOf(h.arena, member)) verbs.push_back(*verb);
  EXPECT_THAT(verbs, ::testing::ElementsAre(HostVerb::Tell));
  // The verb is a dim, not a text cell: nothing is left on d.verb.
  for (const auto member : spineMembers(h))
    EXPECT_FALSE(
        h.arena.linked(member, h.core.findOrMintDimension("d.verb"), Posward));
}

TEST(VagentDeclsTest, StepMarkDimsAreInTheAgentFilingSet) {
  for (const auto name : kHostVerbDimNames)
    EXPECT_TRUE(std::ranges::find(kAgentDimensionNames, name) !=
                std::ranges::end(kAgentDimensionNames))
        << name;
  for (const auto name :
       {kVarSlotDimName, kPredicateDimName, kParentPeerDimName})
    EXPECT_TRUE(std::ranges::find(kAgentDimensionNames, name) !=
                std::ranges::end(kAgentDimensionNames))
        << name;
  EXPECT_EQ(hostVerbName(HostVerb::EffectCall), "effectcall");
  EXPECT_EQ(hostVerbName(HostVerb::Tell), "tell");
}

TEST(VagentDeclsTest, DeclaredVarHolderIsMarkedOnItsDim) {
  DeclHarness h;
  const auto image = h.lower("module demo\nagent A { var n: Int := 5 }");
  ASSERT_TRUE(image.has_value());
  const auto marks = StepMarks::resolve(h.core);
  const auto rec   = varsRecord(h.arena, h.core, image->agentCell, "n", false);
  ASSERT_TRUE(rec.has_value());
  const auto holder = h.arena.linked(*rec, h.core.dims().values, Posward);
  ASSERT_TRUE(holder.has_value());
  EXPECT_TRUE(StepMarks::has(h.arena, *holder, marks.varSlot));
  // The mark is no longer a name on the holder.
  EXPECT_FALSE(h.arena.linked(*holder, h.core.dims().name, Posward));
}

TEST(VagentDeclsTest, PredicateSymbolIsMarkedOnItsDim) {
  DeclHarness h;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "predicate fact(v: Int)\nagent A { }");
  ASSERT_TRUE(image.has_value());
  const auto marks = StepMarks::resolve(h.core);
  const auto fact  = symbolNamed(h, "fact");
  const auto tick  = symbolNamed(h, "Tick");
  ASSERT_TRUE(fact.has_value());
  ASSERT_TRUE(tick.has_value());
  EXPECT_TRUE(StepMarks::has(h.arena, *fact, marks.predicate));
  EXPECT_FALSE(StepMarks::has(h.arena, *tick, marks.predicate));
  EXPECT_FALSE(varsRecord(h.arena, h.core, *fact, "symKind", false));
}

TEST(VagentDeclsTest, ParentPeerIsMarkedAndAnOrdinaryNameIsNot) {
  DeclHarness h;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "predicate fact(v: Int)\n"
                             "agent A { on Tick { tell parent fact(1);\n"
                             "  tell self fact(2) } }");
  ASSERT_TRUE(image.has_value());
  const auto marks = StepMarks::resolve(h.core);
  std::map<std::string, bool> markedByName;
  for (const auto member : spineMembers(h)) {
    if (!marks.verbOf(h.arena, member)) continue;
    const auto rec = varsRecord(h.arena, h.core, member, "peer", false);
    ASSERT_TRUE(rec.has_value());
    const auto peer = h.arena.linked(*rec, h.core.dims().values, Posward);
    ASSERT_TRUE(peer.has_value());
    markedByName[std::string{h.arena.textOf(*peer)}] =
        StepMarks::has(h.arena, *peer, marks.parentPeer);
  }
  EXPECT_THAT(markedByName,
              ::testing::ElementsAre(::testing::Pair("parent", true),
                                     ::testing::Pair("self", false)));
}
