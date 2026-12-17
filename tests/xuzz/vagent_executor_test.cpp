// M1 harness (actor-executor §11.3): a lowered program image plus one
// WorkerContext drives VagentExecutor turns directly — no mesh plumbing —
// asserting the §3.2 protocol: base-CP/mark discipline, $turn, the
// bounded journal, `on` dispatch, and zero residuals.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "../../apps/common/xanadu/relocation_marks.hpp"
#include "../../apps/common/xanadu/vagent/compiler.hpp"
#include "../../apps/common/xanadu/vagent/decls.hpp"
#include "../../apps/common/xanadu/vagent/executor.hpp"
#include "../../apps/common/xanadu/vagent/expr.hpp"
#include "../../apps/common/xanadu/vagent/frontend.hpp"
#include "../../apps/common/xanadu/vagent/inlang_checker.hpp"
#include "../../apps/common/xanadu/vagent/inlang_emitter.hpp"
#include "../../apps/common/xanadu/vagent/inlang_parser.hpp"
#include "../../apps/common/xanadu/vagent/manifest.hpp"
#include "../../apps/common/xanadu/vagent/materialize.hpp"
#include "../../apps/common/xanadu/vagent/meta.hpp"
#include "../../apps/common/xanadu/vagent/parser.hpp"
#include "../../apps/common/xanadu/vagent/r1_ast.hpp"
#include "../../apps/common/xanadu/vagent/records.hpp"
#include "../../apps/common/xanadu/vagent/signature.hpp"
#include "../../apps/common/xanadu/vagent/staged_driver.hpp"
#include "../../apps/common/xanadu/vagent/step_marks.hpp"
#include "../../apps/common/xanadu/vagent/term_args.hpp"
#include "../support/fragment_descriptor.hpp"
#include "../support/vagent_image.hpp"

namespace {

using namespace xanadu::vagent;
using xanadu::identity::ActorPid;
using xanadu::identity::MessageType;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::WorkerContext;
using zigzag::vortex::mesh::ActorExecution;
using zigzag::vortex::mesh::ActorGrant;
using zigzag::vortex::mesh::ActorMessage;

/// @p term's argument values in order, read through vql's term layout.
[[nodiscard]] std::vector<CellRef> termArgValues(zigzag::vortex::VortexCore &core,
                                                 CellRef term) {
  std::vector<CellRef> out;
  for (const auto &arg : xanadu::vagent::termArgs(core, term))
    out.push_back(arg.value);
  return out;
}

/// The cell a value cell names: its typed reference, or, for a slot a host
/// wrote as a number, that number.
[[nodiscard]] std::optional<CellRef> namedCell(const zigzag::ArenaManifold &arena,
                                               CellRef value) {
  if (const auto ref = arena.handleTarget(value)) return *ref;
  if (const auto pos = arena.asInt64(value)) return static_cast<CellRef>(*pos);
  return std::nullopt;
}

struct ExecutorHarness {
  WorkerContext ctx;

  std::expected<LoweredImage, std::vector<Diagnostic>>
  lower(std::string_view source) {
    auto artifacts = compileArtifacts(source);
    if (!artifacts) {
      for (const auto &d : artifacts.error())
        fprintf(stderr, "frontend: %s\n", d.detail.c_str());
      return std::unexpected(artifacts.error());
    }
    auto image =
        test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                              &artifacts->expansion, &artifacts->fragmentInfo);
    if (!image)
      for (const auto &d : image.error())
        fprintf(stderr, "lower: %s\n", d.detail.c_str());
    return image;
  }

  ActorExecution execution(std::optional<std::string> event = std::nullopt,
                           std::uint64_t spawnSequence      = 1) {
    ActorExecution exec;
    exec.pid   = ActorPid{"worker", "agent", 1, spawnSequence};
    exec.grant = ActorGrant{.programRef      = "sha256:p",
                            .baseRef         = "sha256:b",
                            .maxInstructions = 100'000,
                            .maxCells        = 10'000};
    if (event) {
      ActorMessage msg;
      msg.type      = MessageType::ActorSend;
      msg.requestId = "req-1";
      msg.value     = *event;
      exec.message  = std::move(msg);
    }
    exec.cursor =
        ctx.vm.spawnCursor(ctx.vm.mintOpcode(OpcodeKind::Halt), "actor");
    return exec;
  }

  std::optional<std::int64_t> turnOf(CellRef agent) {
    const auto rec = varsRecord(ctx.arena, ctx.core, agent, "$turn", false);
    if (!rec) return std::nullopt;
    const auto value =
        ctx.arena.linked(*rec, ctx.core.dims().values, DimVector::POS);
    return value ? ctx.arena.asInt64(*value) : std::nullopt;
  }

  std::optional<std::int64_t> varInt(CellRef agent, std::string_view name) {
    const auto rec = varsRecord(ctx.arena, ctx.core, agent, name, false);
    if (!rec) return std::nullopt;
    const auto holder =
        ctx.arena.linked(*rec, ctx.core.dims().values, DimVector::POS);
    if (!holder) return std::nullopt;
    const auto rendered = ctx.core.render(*holder);
    if (!rendered) return std::nullopt;
    if (const auto *n = std::get_if<std::int64_t>(&*rendered)) return *n;
    return std::nullopt;
  }
};

// A term in the shape the matchers read: Vlog's, functor then arguments.
static CellRef termOf(WorkerContext &ctx, std::string_view functor,
                      std::initializer_list<CellRef> args = {}) {
  return ctx.core.vlog().makeTerm(functor, args);
}

// A record literal's shape: the same term with each argument labelled.
static CellRef
recordOf(WorkerContext &ctx, std::string_view functor,
         std::initializer_list<std::pair<std::string_view, CellRef>> fields) {
  TermBuilder builder{ctx.core, functor};
  for (const auto &[name, value] : fields) builder.field(name, value);
  return builder.build();
}

// A var.slot's holder is a reference cell now, so a bound handle reads back
// through the reference and not as a number.
static std::optional<std::int64_t>
boundHandle(const zigzag::ArenaManifold &arena, CellRef holder) {
  const auto target = arena.handleTarget(holder);
  if (!target) return std::nullopt;
  return static_cast<std::int64_t>(*target);
}

TEST(VagentExecutorTest, WakeTurnBumpsTurnAndLeavesNoResiduals) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nagent A { on Tick { } }");
  ASSERT_TRUE(image);
  const auto outcome = exec(h.execution(), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());
  EXPECT_EQ(*outcome, "ok");
  EXPECT_EQ(h.turnOf(image->agentCell), 1);
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
  // A wake journals no new percept — the lone entry is the first
  // turn's Initialize.
  const auto seen    = h.ctx.core.findOrMintDimension("d.seen");
  const auto journal = zigzag::rankAfter(h.ctx.arena, image->agentCell, seen) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(journal.size(), 1u);
  EXPECT_EQ(h.ctx.arena.textOf(journal.front()), "Initialize");
}

TEST(VagentExecutorTest, MessageTurnJournalsThePerceptAndDispatches) {
  ExecutorHarness h;
  VagentExecutor exec{[](std::string_view key) -> std::optional<std::int64_t> {
    if (key == "vagent.journal_size") return 2;
    return std::nullopt;
  }};
  const auto image = h.lower("module demo\nevent Tick\nevent Tock\nagent A { "
                             "on Tick { } on Tock { } }");
  ASSERT_TRUE(image);
  const auto tick = h.execution("Tick");
  ASSERT_TRUE(exec(tick, h.ctx));
  EXPECT_EQ(h.turnOf(image->agentCell), 1);
  const auto seen      = h.ctx.core.findOrMintDimension("d.seen");
  const auto journalOf = [&] {
    return zigzag::rankAfter(h.ctx.arena, image->agentCell, seen) |
           std::ranges::to<std::vector>();
  };
  auto journal = journalOf();
  // [Initialize, Tick]: creation's percept journals ahead of the
  // message's on the first turn.
  ASSERT_EQ(journal.size(), 2u);
  EXPECT_EQ(h.ctx.arena.textOf(journal.front()), "Initialize");
  EXPECT_EQ(h.ctx.arena.textOf(journal[1]), "Tick");
  // Bound enforced on the next turn: the head drops, newest survives.
  ASSERT_TRUE(exec(h.execution("Tock"), h.ctx));
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  journal = journalOf();
  ASSERT_EQ(journal.size(), 2u);
  EXPECT_EQ(h.ctx.arena.textOf(journal[0]), "Tock");
  EXPECT_EQ(h.ctx.arena.textOf(journal[1]), "Tick");
  EXPECT_EQ(h.turnOf(image->agentCell), 3);
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, NoAgentCellIsATurnFault) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A program without an agent decl fails the turn, never commits.
  const auto image = h.lower("module m\nevent Tick");
  ASSERT_TRUE(image);
  const auto outcome = exec(h.execution(), h.ctx);
  EXPECT_FALSE(outcome);
  EXPECT_EQ(outcome.error(), zigzag::vortex::mesh::ActorError::ExecutionFailed);
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, PendingEventsDrainDuringSettleWithoutJournaling) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Poke\nevent Tick\n"
                             "agent A { on Poke { } on Tick { } }");
  ASSERT_TRUE(image);
  auto &arena      = h.ctx.arena;
  const auto pend  = h.ctx.core.findOrMintDimension("d.pending");
  const auto queue = [&](std::string_view name) {
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, image->agentCell, pend), pend,
                   DimVector::POS, arena.makeCell(std::string{name})));
  };
  queue("Poke");
  queue("Tick");
  queue("NoHandler"); // unknown events dispatch to nothing, still drain

  const auto outcome = exec(h.execution(), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, pend).empty());
  // Internal events are not percepts — the journal holds only the
  // first turn's Initialize.
  const auto seen    = h.ctx.core.findOrMintDimension("d.seen");
  const auto journal = zigzag::rankAfter(arena, image->agentCell, seen) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(journal.size(), 1u);
  EXPECT_EQ(arena.textOf(journal.front()), "Initialize");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, HostVerbStatementRunsThroughTheSegmentSpine) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\npredicate weather(s: Str)\n"
              "agent A { on Tick { believe weather(\"cloudy\") } }");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // The clause carries a +d.step spine: one host-step member.
  const auto step   = h.ctx.core.dims().step;
  const auto clause = [&]() -> CellRef {
    if (const auto sym =
            declarationNamed(arena, h.ctx.core, image->declarations, "Tick"))
      return *zigzag::rankAfter(arena, *sym, h.ctx.core.dims().clause).begin();
    return zigzag::noCell;
  }();
  ASSERT_NE(clause, zigzag::noCell);
  const auto spine =
      zigzag::rankAfter(arena, clause, step) | std::ranges::to<std::vector>();
  ASSERT_EQ(spine.size(), 1u);
  const auto marks = StepMarks::resolve(h.ctx.core);
  EXPECT_EQ(marks.verbOf(arena, spine[0]), std::optional{HostVerb::Believe});

  const auto outcome = exec(h.execution("Tick"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());

  // The host step ran between segments: the weather bank holds
  // weather(cloudy), and the journal still saw the percept.
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto bank = meta.beliefBank("weather");
  ASSERT_TRUE(bank.has_value());
  const auto facts = meta.beliefsOf("weather");
  ASSERT_EQ(facts.size(), 1u);
  const auto grab =
      arena.linked(facts[0], h.ctx.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(grab.has_value());
  EXPECT_EQ(arena.textOf(*grab), "weather");
  const auto arg = termArgs(h.ctx.core, *grab);
  ASSERT_EQ(arg.size(), 1u);
  EXPECT_EQ(arena.textOf(arg[0].value), "cloudy");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MapMethodCallInSpineBodyIsNotACapabilityCall) {
  // r2 vortex M1: `m.get(k)` is `Ident.name`-shaped like `Cap.m(...)`,
  // but `m` names no capacity — it must lower through the scalar
  // segment, not mint an unresolvable capcall host step.
  ExecutorHarness h;
  const auto image = h.lower("module demo\nevent Tick\npredicate done()\n"
                             "agent A {\n"
                             "  on Tick {\n"
                             "    let m := Map{\"a\": 1}\n"
                             "    let v := m.get(\"a\")\n"
                             "    believe done()\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  const auto step   = h.ctx.core.dims().step;
  // Declared symbols ride the declaration table's +d.decl rank; the
  // handler's clause hangs on the event symbol's +d.clause.
  const auto clause = [&]() -> CellRef {
    for (const CellRef sym : zigzag::rankAfter(
             arena, image->declarations, declarationDim(h.ctx.core)))
      if (arena.textOf(sym) == "Tick")
        for (const CellRef c :
             zigzag::rankAfter(arena, sym, h.ctx.core.dims().clause))
          return c;
    return zigzag::noCell;
  }();
  ASSERT_NE(clause, zigzag::noCell);
  const auto spine =
      zigzag::rankAfter(arena, clause, step) | std::ranges::to<std::vector>();

  // A step's verb is the dimension its host-verb mark rides.
  const auto marks = StepMarks::resolve(h.ctx.core);
  std::vector<HostVerb> verbs;
  for (const CellRef member : spine)
    if (const auto verb = marks.verbOf(arena, member)) verbs.push_back(*verb);
  EXPECT_THAT(verbs, ::testing::Not(::testing::Contains(HostVerb::CapCall)));
  EXPECT_THAT(verbs,
              ::testing::Not(::testing::Contains(HostVerb::EffectCall)));
  EXPECT_THAT(verbs, ::testing::Contains(HostVerb::Believe));
}

// -- §6.3-amended selection: virtual weight-order, where fuel, tried ----------

struct SelectorFixture {
  ExecutorHarness h;
  std::unique_ptr<MetaRuntime> meta;
  std::optional<LoweredImage> image;

  CellRef symbol(std::string_view name) {
    const auto table =
        ownDeclarations(h.ctx.arena, h.ctx.core, h.ctx.core.home());
    if (!table) return zigzag::noCell;
    return declarationNamed(h.ctx.arena, h.ctx.core, *table, name)
        .value_or(zigzag::noCell);
  }

  void setup(std::string_view source) {
    auto lowered = h.lower(source);
    EXPECT_TRUE(lowered.has_value());
    if (!lowered) return;
    image      = std::move(*lowered);
    auto binds = mintMetaBindSet(h.ctx.arena, h.ctx.core, h.ctx.core.home(),
                                 image->agentCell);
    EXPECT_TRUE(binds.has_value());
    if (!binds) return;
    meta = std::make_unique<MetaRuntime>(h.ctx.core, h.ctx.vm, *binds);
  }

  // A second MetaRuntime bound to another declared agent — the
  // multi-agent selection tests need each declarer's own view.
  std::unique_ptr<MetaRuntime> metaFor(CellRef agent) {
    auto binds =
        mintMetaBindSet(h.ctx.arena, h.ctx.core, h.ctx.core.home(), agent);
    if (!binds) return nullptr;
    return std::make_unique<MetaRuntime>(h.ctx.core, h.ctx.vm, *binds);
  }

  std::vector<CellRef> clauses(std::string_view goal) {
    return zigzag::rankAfter(h.ctx.arena, symbol(goal),
                             h.ctx.core.dims().clause) |
           std::ranges::to<std::vector>();
  }
};

TEST(VagentSelectTest, WhereGuardsSkipFailingClauses) {
  SelectorFixture f;
  f.setup("module demo\ngoal Work() perform\n"
          "agent A {\n"
          "  plan slow for Work where fail { }\n"
          "  plan fast for Work { }\n"
          "}");
  ASSERT_TRUE(f.meta);
  const auto bank = f.clauses("Work");
  ASSERT_EQ(bank.size(), 2u);
  // Rank order puts slow first, but its where-guard fails to
  // produce — selection lands on fast.
  const auto picked = f.meta->selectClause(f.symbol("Work"));
  ASSERT_TRUE(picked) << picked.error();
  ASSERT_TRUE(picked->has_value());
  EXPECT_EQ(picked->value().first, bank[1]);
}

TEST(VagentSelectTest, MultiArmPlanLowersToSequentialClausesAndSelectsByArm) {
  SelectorFixture f;
  f.setup("module demo\ngoal Pick(n: Int) perform\n"
          "agent A {\n"
          "  plan choose for Pick(?n) {\n"
          "    case 1 => { }\n"
          "    case ?v where v > 5 => { }\n"
          "    default => { }\n"
          "  }\n"
          "}");
  ASSERT_TRUE(f.meta);
  const auto bank = f.clauses("Pick");
  ASSERT_EQ(bank.size(), 3u);
  // The primary arm keeps the plan's own name — the raw decl name
  // `plan_named` resolves verbatim, not the `decl:`-prefixed body-head
  // label; the rest are Name$k.
  EXPECT_EQ(f.h.ctx.arena.textOf(*f.h.ctx.arena.linked(
                bank[0], f.h.ctx.core.dims().name, zigzag::Posward)),
            "choose");
  EXPECT_EQ(f.h.ctx.arena.textOf(*f.h.ctx.arena.linked(
                bank[1], f.h.ctx.core.dims().name, zigzag::Posward)),
            "choose$2");
  const auto pick = [&](std::int64_t n) {
    const auto picked =
        f.meta->selectClause(f.symbol("Pick"), {}, 256, {CellValue{n}});
    EXPECT_TRUE(picked && picked->has_value());
    return picked && picked->has_value() ? picked->value().first
                                         : zigzag::noCell;
  };
  EXPECT_EQ(pick(1), bank[0]);
  EXPECT_EQ(pick(9), bank[1]);
  EXPECT_EQ(pick(3), bank[2]);
}

TEST(VagentSelectTest, WeightsOrderSelectionAndTriedSkips) {
  SelectorFixture f;
  f.setup("module demo\ngoal Other() perform\n"
          "agent A {\n"
          "  plan heavy for Other { }\n"
          "  plan light for Other { }\n"
          "}");
  ASSERT_TRUE(f.meta);
  const auto bank = f.clauses("Other");
  ASSERT_EQ(bank.size(), 2u);

  // Equal (absent) weights — rank position breaks the tie.
  auto picked = f.meta->selectClause(f.symbol("Other"));
  ASSERT_TRUE(picked && picked->has_value());
  EXPECT_EQ(picked->value().first, bank[0]);

  // A d.vars weight record flips the order — the virtual order reads
  // the ledger, no relinking.
  ASSERT_TRUE(f.meta->setWeight(bank[1], 5.0).has_value());
  picked = f.meta->selectClause(f.symbol("Other"));
  ASSERT_TRUE(picked && picked->has_value());
  EXPECT_EQ(picked->value().first, bank[1]);

  // The tried-set skips the leader — selection falls to the next
  // untried clause whose guard holds.
  picked = f.meta->selectClause(f.symbol("Other"), {bank[1]});
  ASSERT_TRUE(picked && picked->has_value());
  EXPECT_EQ(picked->value().first, bank[0]);

  // Everything tried — exhaustion is an honest empty.
  picked = f.meta->selectClause(f.symbol("Other"), {bank[0], bank[1]});
  ASSERT_TRUE(picked);
  EXPECT_FALSE(picked->has_value());
}

TEST(VagentSelectTest, SameModuleTwoAgentsIsolateGoalClauses) {
  // Two agents in ONE module plan for the same goal: they share the
  // module's single Work symbol, so without per-clause +d.holder
  // ownership selectClause picked the rank-first clause for either
  // bound agent — B's adopt would run A's plan. mintClause stamps each
  // clause's owner and selection now filters candidates the way
  // dispatchEvent filters `on` clauses: the mark must name the bound
  // agent or its agent type.
  SelectorFixture f;
  f.setup("module demo\ngoal Work() perform\n"
          "agent A {\n"
          "  plan pa for Work { }\n"
          "}\n"
          "agent B {\n"
          "  plan pb for Work { }\n"
          "}");
  ASSERT_TRUE(f.meta);
  ASSERT_TRUE(f.image);
  ASSERT_EQ(f.image->agents.size(), 2u);
  const auto bank = f.clauses("Work");
  ASSERT_EQ(bank.size(), 2u);
  // Rank order is lowering order — A's clause files first. The marks
  // name their declarers outright.
  const auto holderDim = f.h.ctx.core.findDimension("d.holder");
  ASSERT_TRUE(holderDim);
  EXPECT_EQ(
      clauseOwnerCell(f.h.ctx.arena, *holderDim, bank[0], f.symbol("Work"))
          .value_or(zigzag::noCell),
      f.image->agents[0]);
  EXPECT_EQ(
      clauseOwnerCell(f.h.ctx.arena, *holderDim, bank[1], f.symbol("Work"))
          .value_or(zigzag::noCell),
      f.image->agents[1]);

  // Bound to the primary agent, selection lands on its own clause.
  auto picked = f.meta->selectClause(f.symbol("Work"));
  ASSERT_TRUE(picked) << picked.error();
  ASSERT_TRUE(picked->has_value());
  EXPECT_EQ(picked->value().first, bank[0]);

  // Bound to the second agent, selection lands on its own clause —
  // never the rank-earlier sibling's.
  auto metaB = f.metaFor(f.image->agents[1]);
  ASSERT_TRUE(metaB);
  picked = metaB->selectClause(f.symbol("Work"));
  ASSERT_TRUE(picked) << picked.error();
  ASSERT_TRUE(picked->has_value());
  EXPECT_EQ(picked->value().first, bank[1]);
}

TEST(VagentExecutorTest, EmitMintsAnOutboxRecord) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Tock\n"
                             "agent A { on Tick { emit Tock{} } }");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  const auto outcome = exec(h.execution("Tick"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());

  // §3.7: one cell-legible entry on +d.outbox — kind/payload/id
  // fields readable through the vars records.
  const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
  const auto entries = zigzag::rankAfter(arena, image->agentCell, outbox) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(entries.size(), 1u);
  const auto fieldOf = [&](std::string_view name) -> CellRef {
    const auto rec = varsRecord(arena, h.ctx.core, entries[0], name, false);
    if (!rec) return zigzag::noCell;
    const auto v = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return v ? *v : zigzag::noCell;
  };
  EXPECT_EQ(arena.textOf(fieldOf("kind")), "emit");
  // The payload rides a scalar ref — program-image term cells take
  // one inbound edge per dim, so records never edge-link them.
  const auto payloadRef = referentOf(arena, fieldOf("payload"));
  ASSERT_TRUE(payloadRef.has_value());
  EXPECT_EQ(arena.textOf(*payloadRef), "Tock");
  // §3.7's idempotence triple: sender-name hash + turn + position.
  const auto expected =
      std::format("{}:{}:{}", std::hash<std::string>{}("A"), 1, 0);
  EXPECT_EQ(arena.textOf(fieldOf("id")), expected);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, EmitMarshalsRecordFieldsOntoThePayload) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Seen { v: Int }\n"
                             "agent A { on Tick { emit Seen{v: 1} } }");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  const auto outcome = exec(h.execution("Tick"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());

  // The payload cell carries the event name; fields marshal as
  // +d.step children each +d.name-labeled — textOf still reads Seen.
  const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
  const auto entries = zigzag::rankAfter(arena, image->agentCell, outbox) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(entries.size(), 1u);
  const auto rec = varsRecord(arena, h.ctx.core, entries[0], "payload", false);
  ASSERT_TRUE(rec.has_value());
  const auto payloadScalar =
      arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(payloadScalar.has_value());
  const auto payloadRef = referentOf(arena, *payloadScalar);
  ASSERT_TRUE(payloadRef.has_value());
  const auto payload = *payloadRef;
  EXPECT_EQ(arena.textOf(payload), "Seen");
  const auto fields = termArgs(h.ctx.core, payload);
  ASSERT_EQ(fields.size(), 1u);
  EXPECT_EQ(fields[0].name, std::optional<std::string>{"v"});
  EXPECT_EQ(arena.textOf(fields[0].value), "1");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, SpineLetFlowsIntoEmitField) {
  // `let x := 5` is a scalar segment; `emit Seen{v: x}` is a host-step
  // member. The let's binding must reach the emit's arg marshaling —
  // evalMetaArg resolves idents only through intention/agent vars today.
  // Probe the three shapes to isolate where the value is lost.
  auto fieldV = [&](std::string_view onBody) -> std::string {
    ExecutorHarness h;
    VagentExecutor exec;
    const auto img = h.lower(std::string{"module demo\nevent Tick\n"
                                         "event Seen { v: Int }\n"
                                         "agent A {\n  on Tick {\n"} +
                             std::string{onBody} + "\n  }\n}\n");
    if (!img) return {"<lower-fail>"};
    if (!exec(h.execution("Tick"), h.ctx)) return {"<exec-fail>"};
    auto &arena        = h.ctx.arena;
    const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
    const auto entries = zigzag::rankAfter(arena, img->agentCell, outbox) |
                         std::ranges::to<std::vector>();
    if (entries.empty()) return {"<no-emit>"};
    const auto rec =
        varsRecord(arena, h.ctx.core, entries[0], "payload", false);
    if (!rec) return {"<no-payload>"};
    const auto ps =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!ps || !namedCell(arena, *ps)) return {"<no-payload-ref>"};
    const auto payload = *namedCell(arena, *ps);
    const auto fields =
        h.ctx.core.vlog().argumentsOf(payload);
    if (fields.empty()) return {"<no-fields>"};
    const auto fn = h.ctx.core.vlog().fieldNameOf(fields[0]);
    if (fn && *fn != "v") return {"<wrong-field>"};
    // factValue's read order — typed bits before the text channel — so a
    // spine-let cell (Int bits, no text) reports its value like a literal.
    if (const auto n = arena.asInt64(fields[0])) return std::to_string(*n);
    if (const auto d = arena.asDouble(fields[0])) return std::to_string(*d);
    if (const auto b = arena.asBool(fields[0])) return *b ? "true" : "false";
    return arena.textOf(fields[0]);
  };
  EXPECT_EQ(fieldV("emit Seen{v: 5}"), "5");
  // A `let` in a scalar segment does not disturb a following host-step
  // member whose args are literals — the segment runs, then emit fires.
  EXPECT_EQ(fieldV("let x := 5\n    emit Seen{v: 5}"), "5");
  // §5.2: a clause-local used *as* a host-step arg now resolves — the
  // frame exports `let x`'s cell and emit marshals `x` as that cell, so
  // the field binds the value the declaring segment wrote.
  EXPECT_EQ(fieldV("let x := 5\n    emit Seen{v: x}"), "5");
}

TEST(VagentExecutorTest, SpineLetFlowsIntoComputedEmitField) {
  // §5.2: a *computed* field (`v: x + 1`) can't marshal directly —
  // marshalTermExpr refuses the Binary — so emitSpine freezes it into a
  // synthetic `let _emit<N>` on the scalar run (the match-scrutinee
  // pattern) and rewrites the field to that let's ident. flushRun
  // exports the temp's cell and the field binds it, so v reads 6.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "event Seen { v: Int }\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    emit Seen{v: x + 1}\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena        = h.ctx.arena;
  const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
  const auto entries = zigzag::rankAfter(arena, img->agentCell, outbox) |
                       std::ranges::to<std::vector>();
  ASSERT_FALSE(entries.empty());
  const auto rec = varsRecord(arena, h.ctx.core, entries[0], "payload", false);
  ASSERT_TRUE(rec);
  const auto ps = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(ps && namedCell(arena, *ps));
  const auto payload = *namedCell(arena, *ps);
  const auto fields =
      h.ctx.core.vlog().argumentsOf(payload);
  ASSERT_FALSE(fields.empty());
  EXPECT_EQ(arena.asInt64(fields[0]).value_or(-1), 6);
}

TEST(VagentExecutorTest, ComputedEmitFieldsHoistIndependently) {
  // §5.2: each computed field freezes into its own `_emit<N>` temp, so
  // a record mixing literals and several computed fields marshals all
  // of them — x=5, y=2 gives v=x+1=6, w=x*y=10, s="hi" passthrough.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "event Seen { v: Int, w: Int, s: Str }\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    let y := 2\n"
                           "    emit Seen{v: x + 1, w: x * y, s: \"hi\"}\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena        = h.ctx.arena;
  const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
  const auto entries = zigzag::rankAfter(arena, img->agentCell, outbox) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(entries.size(), 1u);
  const auto rec = varsRecord(arena, h.ctx.core, entries[0], "payload", false);
  ASSERT_TRUE(rec);
  const auto ps = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(ps && namedCell(arena, *ps));
  const auto payload = *namedCell(arena, *ps);
  const auto fields =
      h.ctx.core.vlog().argumentsOf(payload);
  ASSERT_EQ(fields.size(), 3u);
  EXPECT_EQ(arena.asInt64(fields[0]).value_or(-1), 6);
  EXPECT_EQ(arena.asInt64(fields[1]).value_or(-1), 10);
  EXPECT_EQ(arena.textOf(fields[2]), "hi");
}

TEST(VagentExecutorTest, GuardedComputedEmitFieldHoists) {
  // §5.2: a computed field inside an `if` branch can't ride the shared
  // run — its temp needs match's dedicated force-export segment. When
  // every ident resolves through the spine frame (x is a top-level
  // let), the guarded emit lowers and v reads x + 1 = 6.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "event Seen { v: Int }\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    if x > 0 then {\n"
                           "      emit Seen{v: x + 1}\n"
                           "    }\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena        = h.ctx.arena;
  const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
  const auto entries = zigzag::rankAfter(arena, img->agentCell, outbox) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(entries.size(), 1u);
  const auto rec = varsRecord(arena, h.ctx.core, entries[0], "payload", false);
  ASSERT_TRUE(rec);
  const auto ps = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(ps && namedCell(arena, *ps));
  const auto payload = *namedCell(arena, *ps);
  const auto fields =
      h.ctx.core.vlog().argumentsOf(payload);
  ASSERT_FALSE(fields.empty());
  EXPECT_EQ(arena.asInt64(fields[0]).value_or(-1), 6);
}

TEST(VagentExecutorTest, GuardedComputedEmitBranchPrivateLetStaysStubbed) {
  // The dedicated temp segment can't see a branch-private `let`, so a
  // computed field naming one isn't spine-frame resolvable — the emit
  // keeps the refused-body stub and never reaches the outbox.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "event Seen { v: Int }\n"
                           "agent A {\n  on Tick {\n"
                           "    if 1 > 0 then {\n"
                           "      let y := 7\n"
                           "      emit Seen{v: y + 1}\n"
                           "    }\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
  const auto entries = zigzag::rankAfter(h.ctx.arena, img->agentCell, outbox) |
                       std::ranges::to<std::vector>();
  EXPECT_TRUE(entries.empty());
}

TEST(VagentExecutorTest, AskRunsASpineBodiedAnswerAndBindsTheTail) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2: an `answer` whose body needs a host-step spine — here a
  // `std:meta` introspection call, which clears the read-only/purity
  // gate — lowers `sym +d.values` to a +d.step root instead of a
  // +d.entry fragment. Ask-dispatch branches on that discriminator and
  // runs the spine; the scalar tail is the answer's return value,
  // marshaled like a value-position `def` result. `head_of` is the
  // host step, `42` the producing tail segment.
  const auto image =
      h.lower("module demo\nimport std:meta\nevent Tick\nevent Done\n"
              "question stock(item: Str): Int\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  answer stock(item: Str): Int { let h := head_of(code\"77\");"
              " 42 }\n"
              "  plan o for Outer { let r := ask self.stock(\"oil\") "
              "within 9s else -1;\n"
              "                     emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Turn 1 — the ask stages and parks on the request id.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "ask");

  // Deliver the request; the receiver's turn runs the spine answer —
  // the head_of host step then the `42` tail — and stages the reply.
  const auto requests =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[0]);
  ASSERT_EQ(requests.size(), 1u);
  exec.deliver(arena, h.ctx.core, requests.front());
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[1].kind, "answer");
  EXPECT_EQ(outbox[1].percept, "stock");
  EXPECT_TRUE(outbox[1].fault.empty()) << "spine answer faulted";

  const auto replies =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[1]);
  ASSERT_EQ(replies.size(), 1u);
  exec.deliver(arena, h.ctx.core, replies.front());

  // Turn 3 — the wake binds the spine tail's value: `r` reads 42.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r.has_value());
  const auto rv = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv.has_value());
  EXPECT_EQ(arena.asInt64(*rv).value_or(0), 42);
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, SpineWhileFieldLoopDegradesAudited) {
  ExecutorHarness h;
  VagentExecutor exec;
  // `while count > 0 do { count := count-1; emit Tock{} }` — count is an
  // agent field (mutable via :=), the only loop state a spine member can
  // see without the activation frame. A spine body has no back-edge: the
  // while falls into a scalar run segment whose emit cannot lower, so
  // emitDeclHead stubs it and files the def under image.stubbed. The
  // member still runs (the stub is a Unit no-op), so the loop silently
  // does nothing at run time — audited degradation, not a fault.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  var count: Int := 0\n"
                             "  on Boot { count := 3; drain() }\n"
                             "  def drain() {\n"
                             "    while count > 0 do {\n"
                             "      count := count - 1\n"
                             "      emit Tock{}\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  // The degraded surface is recorded: drain filed under stubbed.
  EXPECT_NE(std::find(image->stubbed.begin(), image->stubbed.end(), "drain"),
            image->stubbed.end());
  const auto outcome = exec(h.execution("Boot"), h.ctx);
  ASSERT_TRUE(outcome) << "exec refused";
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int tocks = 0;
  for (const auto &e : outbox)
    if (e.kind == "emit") ++tocks;
  // The while never iterated: count keeps the on-Boot value, no Tock.
  EXPECT_EQ(h.varInt(image->agentCell, "count"), 3);
  EXPECT_EQ(tocks, 0);
}

TEST(VagentExecutorTest, OnHandlerGuardEvaluatesBeforeTheBody) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The [guard] is a real filter now — before this, dispatch ran every
  // clause's body unconditionally. `emit` makes the selection visible:
  // the failing guard's handler stages nothing, the succeeding one's does.
  const auto image =
      h.lower("module demo\nevent Tick\nevent Fired\nevent Nope\n"
              "agent A {\n"
              "  on Tick [2 > 3] { emit Nope{} }\n"
              "  on Tick [1 < 2] { emit Fired{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Fired");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, OnHandlerGuardArityBindsFromTheDeliveredPayload) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A param'd event's clause declares the event's fields as its guard
  // head's params — `where ()` on Ping is arity 1, not arity 0. A
  // name-only percept can't satisfy the contract, so dispatch reads
  // the arity refusal as a falsy guard and skips the clause; the
  // delivered record supplies `n` by name and the handler fires.
  const auto image = h.lower("module demo\nevent Ping { n: Int }\nevent Fired\n"
                             "agent A { on Ping { emit Fired{} } }");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  ASSERT_TRUE(exec(h.execution("Ping"), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_TRUE(outbox.empty())
      << "name-only Ping can't bind the declared field — handler "
         "skips, not faults";

  const auto term = recordOf(h.ctx, "Ping", {{"n", arena.makeCell("5")}});
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "Ping",
                        .payloadCell = term});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Fired");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, OnHandlerFieldAccessReadsTheDeliveredPayload) {
  ExecutorHarness h;
  VagentExecutor exec;
  // `as a` binds the delivered term and `a.severity` lowers to #FIND —
  // a name-keyed hop over the payload's +d.step rank. A loud alarm
  // fires; a quiet one fails the guard; a bare name-only percept can't
  // bind `severity` at all and the clause skips without faulting.
  const auto image =
      h.lower("module demo\nevent Alarm { severity: Int }\nevent Loud\n"
              "agent A { on Alarm as a [a.severity > 5] { emit Loud{} } }");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  const auto alarm = [&](std::string_view text, std::int64_t bits) {
    const auto field = arena.makeCell(text);
    zigzag::expectWritten(arena.setValueBits(
        field, xanadu::ValueKind::Int64, std::bit_cast<std::uint64_t>(bits)));
    return recordOf(h.ctx, text, {{"severity", field}});
  };
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "Alarm",
                        .payloadCell = alarm("Alarm", 9)});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Loud");

  // drainOutbox reads without consuming — a failed guard shows as the
  // count *not* growing, not as an empty rank.
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "Alarm",
                        .payloadCell = alarm("Alarm", 2)});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_EQ(outbox.size(), 1u) << "severity 2 must fail the guard";

  // A name-only percept can't bind the declared `severity` param —
  // the arity refusal skips the clause before the guard runs, and the
  // turn still completes cleanly.
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "Alarm",
                        .payloadCell = arena.makeCell("Alarm")});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_EQ(outbox.size(), 1u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, ConsumeSpendsTheEventForLaterHandlersOnly) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The guide's consume contract: a matching handler that runs
  // `consume` stops *later* handlers of the same event; statements
  // after consume inside its own body still run, and a handler whose
  // guard fails never consumes — later handlers still see the event.
  const auto image =
      h.lower("module demo\nevent Tick\nevent Big\nevent Mid\nevent Small\n"
              "agent A {\n"
              "  on Tick [2 > 3] { emit Small{}; consume }\n"
              "  on Tick { emit Big{}; consume; emit Mid{} }\n"
              "  on Tick { emit Small{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].payload, "Big");
  EXPECT_EQ(outbox[1].payload, "Mid");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, HandlerPriorityOrdersBeforeDeclarationOrder) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §3.5's merged order: priority first (higher runs earlier), ties
  // keep declaration order. The first-declared handler carries no
  // priority, so priority 2's handler emits ahead of it.
  const auto image = h.lower("module demo\nevent Tick\nevent Low\nevent High\n"
                             "agent A {\n"
                             "  on Tick { emit Low{} }\n"
                             "  on Tick priority 2 { emit High{} }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].payload, "High");
  EXPECT_EQ(outbox[1].payload, "Low");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AgentVarReadsInGuardsAndWritesThroughBodies) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The guide's counting shape: `var` mints the agent's state slot,
  // the guard reads it live, and `high := high + 1` writes through
  // the record's holder at run time — durable across turns.
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "agent A {\n"
              "  var high: Int := 0\n"
              "  on Tick [high < 2] { high := high + 1; emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena       = h.ctx.arena;
  const auto highOf = [&]() -> std::int64_t {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, "high", false);
    if (!rec) return -1;
    const auto holder =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!holder) return -1;
    const auto rendered = h.ctx.core.render(*holder);
    if (!rendered) return -1;
    if (const auto *n = std::get_if<std::int64_t>(&*rendered)) return *n;
    return -1;
  };

  // Ticks 1-2 satisfy high<2 and count; tick 3 fails the guard, so
  // neither the write nor the emit happens.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(highOf(), 2);
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].payload, "Done");
  EXPECT_EQ(outbox[1].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

// -- stdlib-plan P0 probes: the member-def idioms P1-P4 spread ----------
// Each fires a member `def` through an `on` handler and reads the result
// back through an agent `var`. A red probe means the idiom needs its
// stated fallback (defer to post-5.2), not a C++ workaround.

TEST(VagentExecutorTest, MatchInMemberDefDispatchesThroughOnHandler) {
  ExecutorHarness h;
  VagentExecutor exec;
  // P0(a): `match` as a member-def body expression — the literal→literal
  // dispatch idiom P2 spreads across stdlib/*.vagent. classify(2) must
  // select the `2` arm through the on-handler member-call path.
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "agent A {\n"
              "  var result: Int := 0\n"
              "  def classify(n: Int): Int {\n"
              "    match n with { 1 => { 10 }; 2 => { 20 }; _ => { 0 } }\n"
              "  }\n"
              "  on Tick { result := classify(2) }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "result"), 20);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MapMutationInMemberDefUpdatesInPlace) {
  ExecutorHarness h;
  VagentExecutor exec;
  // P0(b): `m.set(k,v)` inside a member def — #MAP_SET mutates the map
  // root in place and returns it, so a bare `m.set(...)` statement must
  // leave `m.len()` reading 2. This is the only mutable name→value
  // surface the refactor keeps; match owns literal dispatch.
  const auto image = h.lower("module demo\nevent Tick\n"
                             "agent A {\n"
                             "  var result: Int := 0\n"
                             "  def probe(): Int {\n"
                             "    let m := Map{\"a\": 1}\n"
                             "    m.set(\"b\", 41)\n"
                             "    m.len()\n"
                             "  }\n"
                             "  on Tick { result := probe() }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "result"), 2);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, SiblingHelperCallRunsThroughMemberDispatch) {
  ExecutorHarness h;
  VagentExecutor exec;
  // P0(c): a member def calling a sibling member def — outer() must
  // reach inner() through the same dispatch the on-handler used, not
  // fall back to a capability or host step.
  const auto image = h.lower("module demo\nevent Tick\n"
                             "agent A {\n"
                             "  var result: Int := 0\n"
                             "  def inner(): Int { 40 }\n"
                             "  def outer(): Int { inner() + 2 }\n"
                             "  on Tick { result := outer() }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "result"), 42);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MemberDefDispatchHandlesForwardRefsAndSafeRecursion) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 member-def dispatch: the member pre-pass mints every def's
  // symbol before bodies lower, and RunCall resolves sym +d.values →
  // head at run — so a def may call a sibling declared *later* in the
  // agent, and may recurse while it only consumes the parameter before
  // the nested call (the accumulator is a constant). Both bind through
  // the same RunCall/RunResume pair the on-handler uses.
  //
  // Known boundary (harmonization plan, traversal notes): recursive
  // member `def`s are non-reentrant — param/local slots are shared
  // across calls, so a def that reads a param *after* a nested call
  // returns sees the deepest value (`n * fact(n-1)` mis-evaluates).
  // That shape is asserted nowhere here; iterative algorithms or a
  // reentrancy fix are the tracked remedy.
  const auto image = h.lower("module demo\nevent Tick\n"
                             "agent A {\n"
                             "  var fwd_r: Int := 0\n"
                             "  var cd_r: Int := 0\n"
                             "  var chain_r: Int := 0\n"
                             "  def calls_later(): Int { later() + 1 }\n"
                             "  def later(): Int { 10 }\n"
                             "  def countdown(n: Int): Int {\n"
                             "    if n < 1 then 0 else countdown(n - 1) + 1\n"
                             "  }\n"
                             "  def chain(n: Int): Int {\n"
                             "    if n < 1 then 0 else 1 + chain(n - 1)\n"
                             "  }\n"
                             "  on Tick {\n"
                             "    fwd_r := calls_later()\n"
                             "    cd_r := countdown(4)\n"
                             "    chain_r := chain(4)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "fwd_r"), 11);
  EXPECT_EQ(h.varInt(image->agentCell, "cd_r"), 4);
  EXPECT_EQ(h.varInt(image->agentCell, "chain_r"), 4);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MemberDefRecursionRestoresOperandTemps) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The unsafe recursion shape the dispatch test documents: `n *
  // fact(n-1)` caches `n` into a shared operand temp *before* the nested
  // call runs, and the recursive invocation reuses that same compile-time
  // temp — so without caller-save the outer multiply reads the deepest
  // frame's operand. fact(5) must be 120.
  const auto image = h.lower("module demo\nevent Tick\n"
                             "agent A {\n"
                             "  var r: Int := 0\n"
                             "  def fact(n: Int): Int {\n"
                             "    if n <= 1 then 1 else n * fact(n - 1)\n"
                             "  }\n"
                             "  on Tick { r := fact(5) }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "r"), 120);
}

TEST(VagentExecutorTest, MemberDefMutualRecursionRestoresTemps) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Mutual recursion across two fragments: each def spills its own temps
  // around its call, and P18 scopes each invocation's spill — so the
  // nested is_even re-entry can't corrupt the outer is_even frame.
  // is_even(n)=n*is_odd(n-1), is_odd(n)=is_even(n-1) → is_even(4)=8,
  // is_odd(4)=is_even(3)=0.
  const auto image = h.lower("module demo\nevent Tick\n"
                             "agent A {\n"
                             "  var ev: Int := 0\n"
                             "  var od: Int := 0\n"
                             "  def is_even(n: Int): Int {\n"
                             "    if n == 0 then 1 else n * is_odd(n - 1)\n"
                             "  }\n"
                             "  def is_odd(n: Int): Int {\n"
                             "    if n == 0 then 0 else is_even(n - 1)\n"
                             "  }\n"
                             "  on Tick {\n"
                             "    ev := is_even(4)\n"
                             "    od := is_odd(4)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  // is_even(4): n*is_odd(3) — the operand temp caches n=4 across the
  // nested is_odd→is_even chain; spill must restore it for the multiply.
  EXPECT_EQ(h.varInt(image->agentCell, "ev"), 8);
  EXPECT_EQ(h.varInt(image->agentCell, "od"), 0);
}

TEST(VagentExecutorTest, MemberDefRecursionRestoresClauseLocals) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The spill's live set is every temporary() cell — and clause-local
  // `let` mint through temporary() into localCells_, so they ride the
  // same caller-save channel as params and operand temps. A local bound
  // before the recursive call and read after it returns must see *this*
  // frame's value, not the deepest re-entry's.
  // countdown(2): mark=20 → countdown(1)+20; countdown(1): mark=10 →
  // countdown(0)+10; countdown(0): mark=0 → 0. Total 30.
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "agent A {\n"
              "  var r: Int := 0\n"
              "  def countdown(n: Int): Int {\n"
              "    let mark := n * 10\n"
              "    if n <= 0 then mark else countdown(n - 1) + mark\n"
              "  }\n"
              "  on Tick {\n"
              "    r := countdown(2)\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "r"), 30);
}

TEST(VagentExecutorTest, MemberDefCallEdgeCasesRefuseCleanly) {
  ExecutorHarness h;
  // §5.2 member-def dispatch robustness: a call that violates the def's
  // signature — wrong arity, an undefined callee, a result-type mismatch —
  // must surface a diagnostic (frontend check or lowering), never a
  // silent stub or a runtime mis-bind.
  const auto wrongArity = h.lower("module demo\nevent Tick\nagent A {\n"
                                  "  var r: Int := 0\n"
                                  "  def add(a: Int, b: Int): Int { a + b }\n"
                                  "  on Tick { r := add(1) }\n"
                                  "}");
  EXPECT_FALSE(wrongArity);

  const auto unknownCallee = h.lower("module demo\nevent Tick\nagent A {\n"
                                     "  var r: Int := 0\n"
                                     "  on Tick { r := nosuch() }\n"
                                     "}");
  EXPECT_FALSE(unknownCallee);

  const auto badReturn = h.lower("module demo\nevent Tick\nagent A {\n"
                                 "  var out: Int := 0\n"
                                 "  def give(): Str { \"text\" }\n"
                                 "  on Tick { out := give() }\n"
                                 "}");
  EXPECT_FALSE(badReturn);
}

TEST(VagentExecutorTest, AmbientScanFragmentSurvivesMemberCallBoundary) {
  ExecutorHarness h;
  VagentExecutor exec;
  // P0(d): the converged scan-fragment idiom — `is_digit` takes no
  // subject; bare `any(SET)` reads the ambient d.scan frame the caller
  // opened. `s ? is_digit()` attaches the subject at the composition
  // site, `scan s with {…}` is the multi-goal form, and a bare call with
  // no open frame must fail closed (rankTail == home → no subject).
  // Each hop crosses a member-def RunCall boundary — the property P1's
  // lexer rewrite depends on. Probed through on-handler guards, the
  // plan's dominant goal position. Condition position (`if c ? is_x()`
  // — the §6a Bool-materialization shape) is covered by the next test:
  // member calls there were compiler-refused until the preflight fix.
  const auto image =
      h.lower("module demo\nimport std:goal (any, tab)\nevent Tick\n"
              "agent A {\n"
              "  var hit_subject: Int := 0\n"
              "  var hit_block: Int := 0\n"
              "  var miss_subject: Int := 0\n"
              "  var miss_bare: Int := 0\n"
              "  def is_digit(): Int { any(\"0123456789\") }\n"
              "  on Tick [\"7x\" ? is_digit()] { hit_subject := 1 }\n"
              "  on Tick [scan \"9z\" with { is_digit() & tab(1) }] {\n"
              "    hit_block := 1\n"
              "  }\n"
              "  on Tick [\"x7\" ? is_digit()] { miss_subject := 1 }\n"
              "  on Tick [is_digit()] { miss_bare := 1 }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "hit_subject"), 1);
  EXPECT_EQ(h.varInt(image->agentCell, "hit_block"), 1);
  EXPECT_EQ(h.varInt(image->agentCell, "miss_subject"), 0);
  EXPECT_EQ(h.varInt(image->agentCell, "miss_bare"), 0);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MemberDefCallsComposeInIfConditions) {
  ExecutorHarness h;
  VagentExecutor exec;
  // P0 follow-up: pure member `def` calls are admitted in `if`
  // conditions — the checker's ImpureCondition is the semantic purity
  // gate, and RunCall/RunResume compose under the condition's
  // Choice+cut. This is the §6a Bool-materialization shape:
  // `if c ? is_x() then … else …` lowers through a member-def fragment,
  // hit and miss alike, plus the direct-call and `scan … with` forms.
  const auto image =
      h.lower("module demo\nimport std:goal (any, tab)\nevent Tick\n"
              "agent A {\n"
              "  var direct: Int := 0\n"
              "  var direct_else: Int := 0\n"
              "  var q_hit: Int := 0\n"
              "  var q_miss: Int := 0\n"
              "  var scan_hit: Int := 0\n"
              "  var bare: Int := 0\n"
              "  def is_digit(): Int { any(\"0123456789\") }\n"
              "  def truthy(): Bool { true }\n"
              "  def falsy(): Bool { false }\n"
              "  def probe_direct(): Int { if truthy() then 10 else 20 }\n"
              "  def probe_direct_else(): Int {\n"
              "    if falsy() then 10 else 20\n"
              "  }\n"
              "  def probe_q_hit(): Int {\n"
              "    if \"7x\" ? is_digit() then 1 else 0\n"
              "  }\n"
              "  def probe_q_miss(): Int {\n"
              "    if \"x7\" ? is_digit() then 1 else 0\n"
              "  }\n"
              "  def probe_scan(): Int {\n"
              "    if scan \"9z\" with { is_digit() & tab(1) } then 1 else 0\n"
              "  }\n"
              "  def probe_bare(): Int { if is_digit() then 1 else 0 }\n"
              "  on Tick {\n"
              "    direct := probe_direct()\n"
              "    direct_else := probe_direct_else()\n"
              "    q_hit := probe_q_hit()\n"
              "    q_miss := probe_q_miss()\n"
              "    scan_hit := probe_scan()\n"
              "    bare := probe_bare()\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "direct"), 10);
  EXPECT_EQ(h.varInt(image->agentCell, "direct_else"), 20);
  EXPECT_EQ(h.varInt(image->agentCell, "q_hit"), 1);
  EXPECT_EQ(h.varInt(image->agentCell, "q_miss"), 0);
  EXPECT_EQ(h.varInt(image->agentCell, "scan_hit"), 1);
  EXPECT_EQ(h.varInt(image->agentCell, "bare"), 0);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MemberDefHostVerbBodyRunsThroughSpine) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 slice 1: a member `def`/`answer` body holding a host verb now
  // lowers as a +d.step spine (emitSpine reuse — every scalar segment
  // declares the same params and runSpine feeds one shared args
  // vector), and a statement-position call dispatches through
  // runSpine via a member:call host step. The verbs execute instead of
  // stubbing or refusing.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\nagent A {\n"
                             "  on Boot { poke() }\n"
                             "  def poke() {\n"
                             "    emit Tock{}\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  bool sawEmit = false;
  for (const auto &entry : outbox)
    if (entry.kind == "emit") sawEmit = true;
  EXPECT_TRUE(sawEmit);
}

TEST(VagentExecutorTest, MemberDefSpineCallPassesArgsAndChains) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Slice 1 also covers argument marshalling (each call arg is a subfrag
  // head evaluated under the caller's params) and transitive spine calls
  // — `outer()` calls `inner()` which holds the host verb, so `outer`
  // is spine-bodied too via the pre-pass fixpoint.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  var hits: Int := 0\n"
                             "  on Boot { outer(3) }\n"
                             "  def outer(n: Int) {\n"
                             "    inner(n)\n"
                             "  }\n"
                             "  def inner(n: Int) {\n"
                             "    emit Tock{}\n"
                             "    hits := n + 1\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  bool sawEmit = false;
  for (const auto &entry : outbox)
    if (entry.kind == "emit") sawEmit = true;
  EXPECT_TRUE(sawEmit);
  // `hits := n + 1` is a scalar segment after the host step — it runs
  // with n bound to the call's arg (3), proving params reach spine
  // members.
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 4);
}

TEST(VagentExecutorTest, MemberDefSpineLetSurvivesSpineCall) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A `member:call` host step runs *between* spine segments, so the
  // caller's exported spine-let cell must survive the callee's whole
  // spine — inner's own lets live in different cells and its scalar
  // segments' name-channel temps never span a host-step boundary.
  // outer: x=30, inner() runs, then hits := x + 1 must still read 30.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  var hits: Int := 0\n"
                             "  on Boot { outer(3) }\n"
                             "  def outer(n: Int) {\n"
                             "    let x := n * 10\n"
                             "    inner(n)\n"
                             "    hits := x + 1\n"
                             "  }\n"
                             "  def inner(n: Int) {\n"
                             "    let y := n + 100\n"
                             "    emit Tock{}\n"
                             "    hits := y\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  // inner sets hits := y = 103 mid-call; outer then overwrites with
  // x + 1 = 31 — proving x survived inner's spine intact.
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 31);
}

TEST(VagentExecutorTest, MemberDefLetLocalSurvivesScalarRecursion) {
  ExecutorHarness h;
  VagentExecutor exec;
  // `go` is scalar-bodied — its only call sits inside `if`, which
  // spineCallOf does not lift to a member:call, so it lowers via
  // RunCall+spill (the covered path). This pins that a `let`-bound
  // local, not just an operand temp, is per-activation: go(n) binds
  // x := n*10, recurses while n>0, then accumulates x. Per-activation
  // gives total = 30+20+10+0 = 60; a clobbered local would collapse
  // every level to the deepest write (0) → total = 0. Spine-bodied
  // recursion is a separate, still-gated case (conditional spine
  // calls) — this covers the scalar RunCall spill it does exercise.
  const auto image = h.lower("module demo\nevent Boot\n"
                             "agent A {\n"
                             "  var total: Int := 0\n"
                             "  on Boot { go(3) }\n"
                             "  def go(n: Int) {\n"
                             "    let x := n * 10\n"
                             "    if n > 0 then { go(n - 1) }\n"
                             "    total := total + x\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "total"), 60);
}

TEST(VagentExecutorTest, MemberDefSpineRecursionParamsArePerActivation) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A spine-bodied recursive def — the metacircular pass-calling-
  // itself case. `emit` makes go spine-bodied so the `if` branch's
  // go(n-1) lowers as a guarded member:call (the if-guard mechanism
  // already recurses emitOne into branches). Params are bound
  // per-activation via call args, so summing n across the recursion
  // must give 3+2+1+0 = 6 — this pins that spine-bodied recursion
  // itself runs correctly end to end.
  const auto image = h.lower("module demo\nevent Boot\nevent Tick\n"
                             "agent A {\n"
                             "  var sumn: Int := 0\n"
                             "  on Boot { go(3) }\n"
                             "  def go(n: Int) {\n"
                             "    emit Tick{}\n"
                             "    let x := n * 10\n"
                             "    if n > 0 then { go(n - 1) }\n"
                             "    sumn := sumn + n\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "sumn"), 6);
}

// §5.2 caller-save: a recursive spine def shares one spineBindings map,
// so its let cells would clobber across activations — every level would
// read the deepest write. emitSpine publishes the clause's exported
// lets as a `lets` chain and runSpine snapshots/restores them around
// each member:call, giving per-activation values without minting fresh
// cells. go(n) binds x := n*10 then accumulates it; the save/restore
// sums 30+20+10+0 = 60. Params already worked because args bind per
// call; agent vars are shared state by design.
TEST(VagentExecutorTest, MemberDefSpineRecursionLetsArePerActivation) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Boot\nevent Tick\n"
                             "agent A {\n"
                             "  var total: Int := 0\n"
                             "  on Boot { go(3) }\n"
                             "  def go(n: Int) {\n"
                             "    emit Tick{}\n"
                             "    let x := n * 10\n"
                             "    if n > 0 then { go(n - 1) }\n"
                             "    total := total + x\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "total"), 60);
}

TEST(VagentExecutorTest, StdMetaSpineDefGuardOnSpineLocal) {
  // Does an `if` guard inside a member:call'd spine def see spine-local
  // lets (meta-verb results)? The recursion tests guard on params; this
  // guards on `ok`, a Bool produced by set_link — a spine-local binding.
  // taken==1 proves the guard fragment resolved the spine-local value.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var taken: Int := 0\n"
                             "  var skipped: Int := 0\n"
                             "  def probe(): Int {\n"
                             "    let a := agent_cell()\n"
                             "    let b := make_cell(0)\n"
                             "    let ok := set_link(a, \"d.spin\", b)\n"
                             "    if ok == true then {\n"
                             "      taken := 1\n"
                             "    } else {\n"
                             "      skipped := 1\n"
                             "    }\n"
                             "    0\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    probe()\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "taken"), 1);
  EXPECT_EQ(h.varInt(image->agentCell, "skipped"), 0);
}

TEST(VagentExecutorTest, StdMetaEmitNodeReadsAstLitInt) {
  // First AST-driven slice: a spine-bodied `emit_node(node)` def reads an
  // R1 AST cell — d.name the tag payload (r1_ast.cpp's marshalAstToR1
  // layout puts the literal text there) — parses it with str_to_int and
  // mints an Int64 cell with make_cell. The clause builds a `lit.int "42"`
  // node with make_cell/set_link; emit_node turns it into a cell holding
  // 42 and links it back onto node.d.step. result_ok proves the whole
  // spine ran; kind dispatch (lit.int/binary/ident/unary) is the next
  // slice once the result channel settles.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var result_ok: Bool := false\n"
                             "\n"
                             "  def emit_node(node: Cell): Cell {\n"
                             "    let n := node\n"
                             "    let topt := zz.follow(n, \"d.name\")\n"
                             "    let fb := make_cell(\"FELLBACK\")\n"
                             "    let tc := topt ?? fb\n"
                             "    let tag := zz.text_of(tc)\n"
                             "    let v := str_to_int(tag) ?? 0\n"
                             "    let c := make_cell(v)\n"
                             "    result_ok := set_link(node, \"d.step\", c)\n"
                             "    c\n"
                             "  }\n"
                             "\n"
                             "  on Probe {\n"
                             "    let node := make_cell(\"lit.int\")\n"
                             "    let tag := make_cell(\"42\")\n"
                             "    set_link(node, \"d.name\", tag)\n"
                             "    emit_node(node)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  // result_ok is a Bool var the def wrote def-side from set_link's
  // concrete Bool result — the same meta-verb→var channel validate uses.
  // true proves emit_node ran its whole spine: the d.name follow, text_of,
  // str_to_int and make_cell all executed and the final link landed. The
  // produced Int64 cell's value rides node.d.step; surfacing a Cell's
  // scalar payload out of a spine-bodied def is the still-open result
  // channel (member:call tails carry only the last scalar segment).
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return false;
    return arena.asBool(*val).value_or(false);
  };
  EXPECT_TRUE(readBoolVar("result_ok"));
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitNodeEmitsLitIntFragment) {
  // AST-driven emission, faithful to the R1 layout (lit.int's d.name is a
  // *text* cell): emit_node reads the payload cell into payload_opt
  // (Opt<Cell> — the channel that carries a clean cellref), the clause
  // unwraps it, value_of's the text into lit_text, parses it with
  // str_to_int ?? 0 into v_int, then emit_lit builds the runnable
  // `def f(){v}` fragment — the same spec build emit_const hand-writes —
  // with lit := make_cell(v_int). head_opt (Opt<Cell>) is the proven
  // result channel; runFragment must yield the AST-derived 42, not a
  // hardcoded constant.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var payload_opt: Opt<Cell> := none\n"
                             "  var lit_text: Str := \"\"\n"
                             "  var v_int: Int := 0\n"
                             "  var head_opt: Opt<Cell> := none\n"
                             "  var valid_ok: Bool := false\n"
                             "\n"
                             // read stage: pull the lit.int d.name payload
                             // cell out of the AST. Opt<Cell> is the proven
                             // channel — it carries a clean cellref the clause
                             // can unwrap, unlike a Cell var's holder hop.
                             "  def emit_node(node: Cell): Bool {\n"
                             "    let n := node\n"
                             "    let popt := link_of(n, \"d.name\")\n"
                             "    payload_opt := popt\n"
                             "    true\n"
                             "  }\n"
                             "\n"
                             // emit stage: make_cell reads v_int — an agent
                             // var evalMetaArg resolves — not a def param,
                             // which its ident lookup cannot see.
                             "  def emit_lit(): Opt<Cell> {\n"
                             "    let lit := make_cell(v_int)\n"
                             "    let prod := make_cell(false)\n"
                             "    let zero := make_cell(0)\n"
                             "    let mone := make_cell(-1)\n"
                             "    let tv := make_cell(true)\n"
                             "    let tsucc := make_cell(0)\n"
                             "    let vopt := mint_op(\"Value\")\n"
                             "    let vop := vopt ?? agent_cell()\n"
                             "    let ropt := mint_op(\"Return\")\n"
                             "    let rop := ropt ?? agent_cell()\n"
                             "    op_bind_in(vop, prod)\n"
                             "    op_bind_in(vop, zero)\n"
                             "    op_bind_in(vop, mone)\n"
                             "    op_bind_in(vop, tv)\n"
                             "    op_bind_out(vop, tsucc)\n"
                             "    set_link(vop, \"d.spin\", rop)\n"
                             "    let spec := make_cell(\"frag_ast_lit\")\n"
                             "    let eb := make_cell(vop)\n"
                             "    let rb := make_cell(lit)\n"
                             "    let pb := make_cell(prod)\n"
                             "    let tb := make_cell(\"Int\")\n"
                             "    let ub := make_cell(1)\n"
                             "    let cb := make_cell(1)\n"
                             "    set_var(spec, \"entry\", eb)\n"
                             "    set_var(spec, \"result_slot\", rb)\n"
                             "    set_var(spec, \"produced_slot\", pb)\n"
                             "    set_var(spec, \"result_type\", tb)\n"
                             "    set_var(spec, \"pure\", ub)\n"
                             "    set_var(spec, \"closed\", cb)\n"
                             "    let r0 := make_cell(lit)\n"
                             "    set_link(spec, \"d.refs\", r0)\n"
                             "    let r1 := make_cell(prod)\n"
                             "    set_link(r0, \"d.step\", r1)\n"
                             "    let r2 := make_cell(zero)\n"
                             "    set_link(r1, \"d.step\", r2)\n"
                             "    let r3 := make_cell(mone)\n"
                             "    set_link(r2, \"d.step\", r3)\n"
                             "    let r4 := make_cell(tv)\n"
                             "    set_link(r3, \"d.step\", r4)\n"
                             "    let r5 := make_cell(tsucc)\n"
                             "    set_link(r4, \"d.step\", r5)\n"
                             "    let r6 := make_cell(vop)\n"
                             "    set_link(r5, \"d.step\", r6)\n"
                             "    let r7 := make_cell(prod)\n"
                             "    set_link(r6, \"d.step\", r7)\n"
                             "    let r8 := make_cell(zero)\n"
                             "    set_link(r7, \"d.step\", r8)\n"
                             "    let r9 := make_cell(mone)\n"
                             "    set_link(r8, \"d.step\", r9)\n"
                             "    let r10 := make_cell(tv)\n"
                             "    set_link(r9, \"d.step\", r10)\n"
                             "    let r11 := make_cell(tsucc)\n"
                             "    set_link(r10, \"d.step\", r11)\n"
                             "    let r12 := make_cell(rop)\n"
                             "    set_link(r11, \"d.step\", r12)\n"
                             "    let hopt := build_fragment(spec)\n"
                             "    head_opt := hopt\n"
                             "    let h := hopt!\n"
                             "    valid_ok := validate(h)\n"
                             "    register(h)\n"
                             "    hopt\n"
                             "  }\n"
                             "\n"
                             "  on Probe {\n"
                             "    let node := make_cell(\"lit.int\")\n"
                             "    let tag := make_cell(\"42\")\n"
                             "    set_link(node, \"d.name\", tag)\n"
                             "    emit_node(node)\n"
                             // unwrap the payload cell, read its text, parse
                             // it — str_to_int is Opt<Int>, ?? yields Int.
                             "    let pc := payload_opt!\n"
                             "    lit_text := value_of(pc)\n"
                             "    v_int := str_to_int(lit_text) ?? 0\n"
                             "    emit_lit()\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };

  EXPECT_TRUE(readBoolVar("valid_ok"));
  const CellRef head = readOptCellVar("head_opt");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());

  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto outcome = meta.runFragment(head, {});
  ASSERT_EQ(outcome.refusal, MetaRunOutcome::Refusal::None) << outcome.detail;
  ASSERT_TRUE(outcome.produced);
  ASSERT_TRUE(outcome.result.has_value());
  // The fragment's literal came from the AST node's d.name payload —
  // value_of carried it into v_int, so runFragment must yield the
  // AST-derived 42, not a hardcoded constant.
  const auto *i = std::get_if<std::int64_t>(&*outcome.result);
  ASSERT_NE(i, nullptr) << "expected int64 result";
  EXPECT_EQ(*i, 42);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitNodeDispatchesLitKinds) {
  // Two-way kind dispatch over the shared emit_node read: lit.int and
  // lit.str both carry their payload in d.name, so emit_node extracts it
  // uniformly into payload_opt; the clause renders it (value_of) and the
  // kind tag, then emit_for_kind — a def-side `match` on a Str param, the
  // stdlib's proven dispatch since clause guards can't compare Str —
  // routes each kind to its emitter. lit.str needs no parse (text →
  // make_cell → "hello"); lit.int parses via str_to_int → v_int →
  // make_cell → 42. head_str/head_int capture each fragment head so both
  // arms are proven to produce different runnable results.
  //
  // The fragment DAG build lives in ONE def, emit_value, parameterized by
  // the cur_lit/cur_type agent vars the thin per-kind wrappers set — two
  // heavy builders reusing the same spine `let` names collide at run time
  // (ExecutionFailed) even when only one is invoked, so kind handlers
  // prepare inputs and share the single builder rather than each
  // duplicating the spec assembly.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var payload_opt: Opt<Cell> := none\n"
                             "  var lit_text: Str := \"\"\n"
                             "  var kind_str: Str := \"\"\n"
                             "  var head_str: Opt<Cell> := none\n"
                             "  var head_int: Opt<Cell> := none\n"
                             "  var v_int: Int := 0\n"
                             "  var cur_lit: Cell := agent_cell()\n"
                             "  var cur_type: Str := \"\"\n"
                             "  var head: Opt<Cell> := none\n"
                             "  var valid_ok: Bool := false\n"
                             "  def emit_node(node: Cell): Opt<Cell> {\n"
                             "    let n := node\n"
                             "    let popt := link_of(n, \"d.name\")\n"
                             "    payload_opt := popt\n"
                             "    popt\n"
                             "  }\n"
                             "  def emit_value(): Opt<Cell> {\n"
                             "    let lit := cur_lit\n"
                             "    let prod := make_cell(false)\n"
                             "    let zero := make_cell(0)\n"
                             "    let mone := make_cell(-1)\n"
                             "    let tv := make_cell(true)\n"
                             "    let tsucc := make_cell(0)\n"
                             "    let vopt := mint_op(\"Value\")\n"
                             "    let vop := vopt ?? agent_cell()\n"
                             "    let ropt := mint_op(\"Return\")\n"
                             "    let rop := ropt ?? agent_cell()\n"
                             "    op_bind_in(vop, prod)\n"
                             "    op_bind_in(vop, zero)\n"
                             "    op_bind_in(vop, mone)\n"
                             "    op_bind_in(vop, tv)\n"
                             "    op_bind_out(vop, tsucc)\n"
                             "    set_link(vop, \"d.spin\", rop)\n"
                             "    let spec := make_cell(\"frag_ast_str\")\n"
                             "    let eb := make_cell(vop)\n"
                             "    let rb := make_cell(lit)\n"
                             "    let pb := make_cell(prod)\n"
                             "    let tb := make_cell(cur_type)\n"
                             "    let ub := make_cell(1)\n"
                             "    let cb := make_cell(1)\n"
                             "    set_var(spec, \"entry\", eb)\n"
                             "    set_var(spec, \"result_slot\", rb)\n"
                             "    set_var(spec, \"produced_slot\", pb)\n"
                             "    set_var(spec, \"result_type\", tb)\n"
                             "    set_var(spec, \"pure\", ub)\n"
                             "    set_var(spec, \"closed\", cb)\n"
                             "    let r0 := make_cell(lit)\n"
                             "    set_link(spec, \"d.refs\", r0)\n"
                             "    let r1 := make_cell(prod)\n"
                             "    set_link(r0, \"d.step\", r1)\n"
                             "    let r2 := make_cell(zero)\n"
                             "    set_link(r1, \"d.step\", r2)\n"
                             "    let r3 := make_cell(mone)\n"
                             "    set_link(r2, \"d.step\", r3)\n"
                             "    let r4 := make_cell(tv)\n"
                             "    set_link(r3, \"d.step\", r4)\n"
                             "    let r5 := make_cell(tsucc)\n"
                             "    set_link(r4, \"d.step\", r5)\n"
                             "    let r6 := make_cell(vop)\n"
                             "    set_link(r5, \"d.step\", r6)\n"
                             "    let r7 := make_cell(prod)\n"
                             "    set_link(r6, \"d.step\", r7)\n"
                             "    let r8 := make_cell(zero)\n"
                             "    set_link(r7, \"d.step\", r8)\n"
                             "    let r9 := make_cell(mone)\n"
                             "    set_link(r8, \"d.step\", r9)\n"
                             "    let r10 := make_cell(tv)\n"
                             "    set_link(r9, \"d.step\", r10)\n"
                             "    let r11 := make_cell(tsucc)\n"
                             "    set_link(r10, \"d.step\", r11)\n"
                             "    let r12 := make_cell(rop)\n"
                             "    set_link(r11, \"d.step\", r12)\n"
                             "    let hopt := build_fragment(spec)\n"
                             "    head := hopt\n"
                             "    let h := hopt!\n"
                             "    valid_ok := validate(h)\n"
                             "    register(h)\n"
                             "    hopt\n"
                             "  }\n"
                             "  def emit_strstr(): Opt<Cell> {\n"
                             "    cur_lit := make_cell(lit_text)\n"
                             "    cur_type := \"Str\"\n"
                             "    let r := emit_value()\n"
                             "    head_str := head\n"
                             "    r\n"
                             "  }\n"
                             "  def emit_liti(): Opt<Cell> {\n"
                             "    cur_lit := make_cell(v_int)\n"
                             "    cur_type := \"Int\"\n"
                             "    let r := emit_value()\n"
                             "    head_int := head\n"
                             "    r\n"
                             "  }\n"
                             // kind dispatch lives def-side: match on a Str
                             // param is proven (ast.vagent/arbitration.vagent);
                             // clause guards can't compare Str vars/lets. Each
                             // arm runs its emitter for the side effect — the
                             // emit defs write head_str/head_int — while the
                             // spine-bodied return itself doesn't surface, so
                             // the clause calls emit_for_kind and discards it.
                             "  def emit_for_kind(kind: Str): Opt<Cell> {\n"
                             "    match kind with {\n"
                             "      \"lit.str\" => emit_strstr()\n"
                             "      \"lit.int\" => emit_liti()\n"
                             "      _ => none\n"
                             "    }\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    let node := make_cell(\"lit.str\")\n"
                             "    let tag := make_cell(\"hello\")\n"
                             "    set_link(node, \"d.name\", tag)\n"
                             "    emit_node(node)\n"
                             // unwrap + value_of at clause top level — a
                             // let inside a match/if arm is scoped and
                             // evalMetaArg cannot see it for value_of.
                             "    let pc := payload_opt!\n"
                             "    lit_text := value_of(pc)\n"
                             // value_of, not zz.text_of: make_cell stores a
                             // value facet, which textOf reads as empty.
                             "    kind_str := value_of(node)\n"
                             "    let hres := emit_for_kind(kind_str)\n"
                             // lit.int routes to emit_liti: lit_text carries
                             // the d.name payload "42", str_to_int parses it
                             // into v_int, and emit_liti emits an Int fragment.
                             "    let node2 := make_cell(\"lit.int\")\n"
                             "    let tag2 := make_cell(\"42\")\n"
                             "    set_link(node2, \"d.name\", tag2)\n"
                             "    emit_node(node2)\n"
                             "    let pc2 := payload_opt!\n"
                             "    lit_text := value_of(pc2)\n"
                             "    v_int := str_to_int(lit_text) ?? 0\n"
                             "    kind_str := value_of(node2)\n"
                             "    let hres2 := emit_for_kind(kind_str)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  const auto execOutcome = exec(h.execution("Probe"), h.ctx);
  ASSERT_TRUE(execOutcome) << "exec error="
                           << static_cast<int>(execOutcome.error());
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };
  EXPECT_TRUE(readBoolVar("valid_ok"));

  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  // lit.str routed to emit_strstr: the fragment's literal came from the
  // AST node's d.name payload — value_of carried "hello" into lit_text,
  // so runFragment renders the AST-derived string.
  const CellRef headStr = readOptCellVar("head_str");
  ASSERT_NE(headStr, noCell);
  ASSERT_NE(headStr, h.ctx.core.noneCell());
  const auto outStr = meta.runFragment(headStr, {});
  ASSERT_EQ(outStr.refusal, MetaRunOutcome::Refusal::None) << outStr.detail;
  ASSERT_TRUE(outStr.result.has_value());
  const auto *s = std::get_if<std::string>(&*outStr.result);
  ASSERT_NE(s, nullptr) << "expected string result";
  EXPECT_EQ(*s, "hello");

  // lit.int routed to emit_liti: str_to_int parsed the d.name text "42"
  // into v_int, so the fragment yields the AST-derived integer.
  const CellRef headInt = readOptCellVar("head_int");
  ASSERT_NE(headInt, noCell);
  ASSERT_NE(headInt, h.ctx.core.noneCell());
  const auto outInt = meta.runFragment(headInt, {});
  ASSERT_EQ(outInt.refusal, MetaRunOutcome::Refusal::None) << outInt.detail;
  ASSERT_TRUE(outInt.result.has_value());
  const auto *i = std::get_if<std::int64_t>(&*outInt.result);
  ASSERT_NE(i, nullptr) << "expected int64 result";
  EXPECT_EQ(*i, 42);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitNodeEmitsBinaryFragment) {
  // First compound node: `binary` carries its operator in d.name and its
  // operands as children — children[0] on d.grab, children[1] on the
  // first child's d.step. The clause walks those links with link_of,
  // renders each lit.int payload through value_of → str_to_int into v_l/
  // v_r, and emit_binary mints a real Add op between the operand cells
  // and the Value→Return epilogue — entry is the Add (opChain.front()),
  // result_slot its output cell, spin add→Value→Return. runFragment must
  // yield 42, proving operand extraction feeds a runnable op DAG.
  //
  // emit_binary maps the operator symbol to an opcode name via a def-side
  // match into the bin_opname agent var (mint_op can't see spine lets), so
  // the same operands under "+" and "-" mint Add vs Sub. Its spine `let`s
  // carry a `b` prefix because two heavy builders reusing let names collide
  // at run time (the StdMetaEmitNodeDispatchesLitKinds note). Recursive
  // operand emission (a binary child feeding a parent op) is the next step.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var bin_op: Str := \"\"\n"
                             "  var lit_text_l: Str := \"\"\n"
                             "  var lit_text_r: Str := \"\"\n"
                             "  var v_l: Int := 0\n"
                             "  var v_r: Int := 0\n"
                             "  var bin_opname: Str := \"\"\n"
                             "  var head_bin: Opt<Cell> := none\n"
                             "  var head_bin2: Opt<Cell> := none\n"
                             "  var head_cur: Opt<Cell> := none\n"
                             "  var valid_ok: Bool := false\n"
                             "  def emit_binary(op: Str): Opt<Cell> {\n"
                             "    bin_opname := match op with {\n"
                             "      \"+\" => \"Add\"\n"
                             "      \"-\" => \"Sub\"\n"
                             "      \"*\" => \"Mul\"\n"
                             "      \"/\" => \"Div\"\n"
                             "      _ => \"Add\"\n"
                             "    }\n"
                             "    let blita := make_cell(v_l)\n"
                             "    let blitb := make_cell(v_r)\n"
                             "    let bdst := make_cell(0)\n"
                             "    let baopt := mint_op(bin_opname)\n"
                             "    let baop := baopt ?? agent_cell()\n"
                             "    op_bind_in(baop, blita)\n"
                             "    op_bind_in(baop, blitb)\n"
                             "    op_bind_out(baop, bdst)\n"
                             "    let bprod := make_cell(false)\n"
                             "    let bzero := make_cell(0)\n"
                             "    let bmone := make_cell(-1)\n"
                             "    let btv := make_cell(true)\n"
                             "    let btsucc := make_cell(0)\n"
                             "    let bvopt := mint_op(\"Value\")\n"
                             "    let bvop := bvopt ?? agent_cell()\n"
                             "    let bropt := mint_op(\"Return\")\n"
                             "    let brop := bropt ?? agent_cell()\n"
                             "    op_bind_in(bvop, bprod)\n"
                             "    op_bind_in(bvop, bzero)\n"
                             "    op_bind_in(bvop, bmone)\n"
                             "    op_bind_in(bvop, btv)\n"
                             "    op_bind_out(bvop, btsucc)\n"
                             "    set_link(baop, \"d.spin\", bvop)\n"
                             "    set_link(bvop, \"d.spin\", brop)\n"
                             "    let bspec := make_cell(\"frag_bin\")\n"
                             "    let beb := make_cell(baop)\n"
                             "    let brb := make_cell(bdst)\n"
                             "    let bpb := make_cell(bprod)\n"
                             "    let btb := make_cell(\"Int\")\n"
                             "    let bub := make_cell(1)\n"
                             "    let bcb := make_cell(1)\n"
                             "    set_var(bspec, \"entry\", beb)\n"
                             "    set_var(bspec, \"result_slot\", brb)\n"
                             "    set_var(bspec, \"produced_slot\", bpb)\n"
                             "    set_var(bspec, \"result_type\", btb)\n"
                             "    set_var(bspec, \"pure\", bub)\n"
                             "    set_var(bspec, \"closed\", bcb)\n"
                             "    let br0 := make_cell(blita)\n"
                             "    set_link(bspec, \"d.refs\", br0)\n"
                             "    let br1 := make_cell(blitb)\n"
                             "    set_link(br0, \"d.step\", br1)\n"
                             "    let br2 := make_cell(bdst)\n"
                             "    set_link(br1, \"d.step\", br2)\n"
                             "    let br3 := make_cell(baop)\n"
                             "    set_link(br2, \"d.step\", br3)\n"
                             "    let br4 := make_cell(blita)\n"
                             "    set_link(br3, \"d.step\", br4)\n"
                             "    let br5 := make_cell(blitb)\n"
                             "    set_link(br4, \"d.step\", br5)\n"
                             "    let br6 := make_cell(bdst)\n"
                             "    set_link(br5, \"d.step\", br6)\n"
                             "    let br7 := make_cell(bprod)\n"
                             "    set_link(br6, \"d.step\", br7)\n"
                             "    let br8 := make_cell(bzero)\n"
                             "    set_link(br7, \"d.step\", br8)\n"
                             "    let br9 := make_cell(bmone)\n"
                             "    set_link(br8, \"d.step\", br9)\n"
                             "    let br10 := make_cell(btv)\n"
                             "    set_link(br9, \"d.step\", br10)\n"
                             "    let br11 := make_cell(btsucc)\n"
                             "    set_link(br10, \"d.step\", br11)\n"
                             "    let br12 := make_cell(bvop)\n"
                             "    set_link(br11, \"d.step\", br12)\n"
                             "    let br13 := make_cell(bprod)\n"
                             "    set_link(br12, \"d.step\", br13)\n"
                             "    let br14 := make_cell(bzero)\n"
                             "    set_link(br13, \"d.step\", br14)\n"
                             "    let br15 := make_cell(bmone)\n"
                             "    set_link(br14, \"d.step\", br15)\n"
                             "    let br16 := make_cell(btv)\n"
                             "    set_link(br15, \"d.step\", br16)\n"
                             "    let br17 := make_cell(btsucc)\n"
                             "    set_link(br16, \"d.step\", br17)\n"
                             "    let br18 := make_cell(brop)\n"
                             "    set_link(br17, \"d.step\", br18)\n"
                             "    let bhopt := build_fragment(bspec)\n"
                             "    head_cur := bhopt\n"
                             "    let bh := bhopt!\n"
                             "    valid_ok := validate(bh)\n"
                             "    register(bh)\n"
                             "    bhopt\n"
                             "  }\n"
                             "  on Probe {\n"
                             // binary node: d.name → "+", d.grab → left
                             // lit.int, left's d.step → right lit.int.
                             "    let bn := make_cell(\"binary\")\n"
                             "    let opcell := make_cell(\"+\")\n"
                             "    set_link(bn, \"d.name\", opcell)\n"
                             "    let ln := make_cell(\"lit.int\")\n"
                             "    let ltag := make_cell(\"40\")\n"
                             "    set_link(ln, \"d.name\", ltag)\n"
                             "    let rn := make_cell(\"lit.int\")\n"
                             "    let rtag := make_cell(\"2\")\n"
                             "    set_link(rn, \"d.name\", rtag)\n"
                             "    set_link(bn, \"d.grab\", ln)\n"
                             "    set_link(ln, \"d.step\", rn)\n"
                             // operator: d.name → \"+\".
                             "    let opopt := link_of(bn, \"d.name\")\n"
                             "    bin_op := value_of(opopt!)\n"
                             // left operand: d.grab → lit.int node; its
                             // d.name → \"40\" payload.
                             "    let lopt := link_of(bn, \"d.grab\")\n"
                             "    let lnode := lopt!\n"
                             "    let lpopt := link_of(lnode, \"d.name\")\n"
                             "    lit_text_l := value_of(lpopt!)\n"
                             // right operand: left's d.step sibling.
                             "    let ropt := link_of(lnode, \"d.step\")\n"
                             "    let rnode := ropt!\n"
                             "    let rpopt := link_of(rnode, \"d.name\")\n"
                             "    lit_text_r := value_of(rpopt!)\n"
                             "    v_l := str_to_int(lit_text_l) ?? 0\n"
                             "    v_r := str_to_int(lit_text_r) ?? 0\n"
                             "    let bhres := emit_binary(bin_op)\n"
                             "    head_bin := head_cur\n"
                             // second binary node: identical operands but
                             // operator \"-\" → Sub must yield 38, proving
                             // the operator (not just the shape) drives the op.
                             "    let bn2 := make_cell(\"binary\")\n"
                             "    let opcell2 := make_cell(\"-\")\n"
                             "    set_link(bn2, \"d.name\", opcell2)\n"
                             "    let ln2 := make_cell(\"lit.int\")\n"
                             "    let ltag2 := make_cell(\"40\")\n"
                             "    set_link(ln2, \"d.name\", ltag2)\n"
                             "    let rn2 := make_cell(\"lit.int\")\n"
                             "    let rtag2 := make_cell(\"2\")\n"
                             "    set_link(rn2, \"d.name\", rtag2)\n"
                             "    set_link(bn2, \"d.grab\", ln2)\n"
                             "    set_link(ln2, \"d.step\", rn2)\n"
                             "    let opopt2 := link_of(bn2, \"d.name\")\n"
                             "    bin_op := value_of(opopt2!)\n"
                             "    let lopt2 := link_of(bn2, \"d.grab\")\n"
                             "    let lnode2 := lopt2!\n"
                             "    let lpopt2 := link_of(lnode2, \"d.name\")\n"
                             "    lit_text_l := value_of(lpopt2!)\n"
                             "    let ropt2 := link_of(lnode2, \"d.step\")\n"
                             "    let rnode2 := ropt2!\n"
                             "    let rpopt2 := link_of(rnode2, \"d.name\")\n"
                             "    lit_text_r := value_of(rpopt2!)\n"
                             "    v_l := str_to_int(lit_text_l) ?? 0\n"
                             "    v_r := str_to_int(lit_text_r) ?? 0\n"
                             "    let bhres2 := emit_binary(bin_op)\n"
                             "    head_bin2 := head_cur\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };
  const auto readStrVar = [&](std::string_view name) -> std::string {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return {};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return {};
    const auto rendered = h.ctx.core.render(*val);
    if (!rendered) return {};
    const auto *str = std::get_if<std::string>(&*rendered);
    return str ? *str : std::string{};
  };

  // operand extraction read the real AST links: payloads "40"/"2" feed
  // v_l/v_r; bin_op ends as the second node's "-" (last write).
  EXPECT_EQ(readStrVar("bin_op"), "-");
  EXPECT_EQ(readStrVar("lit_text_l"), "40");
  EXPECT_EQ(readStrVar("lit_text_r"), "2");
  EXPECT_TRUE(readBoolVar("valid_ok"));

  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto expectInt = [&](const char *var, std::int64_t want) {
    const CellRef head = readOptCellVar(var);
    EXPECT_NE(head, noCell);
    EXPECT_NE(head, h.ctx.core.noneCell());
    const auto out = meta.runFragment(head, {});
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
    ASSERT_TRUE(out.result.has_value());
    const auto *i = std::get_if<std::int64_t>(&*out.result);
    EXPECT_NE(i, nullptr) << "expected int64 result";
    if (i) EXPECT_EQ(*i, want);
  };
  // Same operands, different operator: "+"→Add gives 42, "-"→Sub gives 38.
  expectInt("head_bin", 42);
  expectInt("head_bin2", 38);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaCellChannelProbe) {
  // Isolate the recursive-emission channel before retrying emit_expr:
  // can a Cell-typed agent var carry a cellref through `:=` and back out
  // to C++? in_node feeds emit_lit (let node := in_node → zz.text_of →
  // link_of → str_to_int → xo := make_cell). If xo renders 42, the
  // agent-var Cell channel works and recursion's ExecutionFailed is
  // specifically the nested member:call frame, not the channel itself.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var in_node: Cell := agent_cell()\n"
                             "  var xo: Cell := agent_cell()\n"
                             "  var dbg: Str := \"\"\n"
                             "  var lt: Str := \"\"\n"
                             "  var xv: Int := 0\n"
                             "  def tcell(s: Str): Cell {\n"
                             "    let c := make_cell(\"\")\n"
                             "    zz.set_text(c, s)\n"
                             "    c\n"
                             "  }\n"
                             "  def emit_lit() {\n"
                             "    let node := in_node\n"
                             "    let nk := zz.text_of(node)\n"
                             "    if nk == \"lit.int\" then {\n"
                             "      let popt := link_of(node, \"d.name\")\n"
                             "      let pcell := popt!\n"
                             "      lt := zz.text_of(pcell)\n"
                             "      xv := str_to_int(lt) ?? 0\n"
                             "      xo := make_cell(xv)\n"
                             "      dbg := \"OK\"\n"
                             "    } else {\n"
                             "      dbg := \"BAD\"\n"
                             "    }\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    let n := tcell(\"lit.int\")\n"
                             "    let tag := tcell(\"42\")\n"
                             "    set_link(n, \"d.name\", tag)\n"
                             "    in_node := n\n"
                             "    emit_lit()\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readStrVar = [&](std::string_view name) -> std::string {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return {};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return {};
    const auto rendered = h.ctx.core.render(*val);
    if (!rendered) return {};
    const auto *str = std::get_if<std::string>(&*rendered);
    return str ? *str : std::string{};
  };
  EXPECT_EQ(readStrVar("dbg"), "OK");

  // xo holds a cellref; follow it to the cell and read its int value.
  const auto xrec =
      varsRecord(arena, h.ctx.core, image->agentCell, "xo", false);
  ASSERT_TRUE(xrec);
  const auto xval =
      arena.linked(*xrec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(xval);
  const auto xpos = namedCell(arena, *xval);
  ASSERT_TRUE(xpos);
  const CellRef xcell = *xpos;
  ASSERT_NE(xcell, h.ctx.core.noneCell());
  const auto xrender = h.ctx.core.render(xcell);
  ASSERT_TRUE(xrender.has_value());
  const auto *xi = std::get_if<std::int64_t>(&*xrender);
  ASSERT_NE(xi, nullptr) << "xo cell did not render int64";
  EXPECT_EQ(*xi, 42);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaDefToDefCellChannel) {
  // The recursion mechanism emit_expr needs: a def extracts a child cell
  // into a spine let (link_of → let lnode := lopt!), hands it to an agent
  // var (in_node := lnode — agent ← def-let), and a nested member:call
  // reads it back (let node := in_node). If dbg lands "lit.int", def→def
  // Cell passing through an agent var survives member:call re-entry and
  // recursion is viable; if it faults or misreads, that's the blocker.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var in_node: Cell := agent_cell()\n"
                             "  var dbg: Str := \"\"\n"
                             "  def tcell(s: Str): Cell {\n"
                             "    let c := make_cell(\"\")\n"
                             "    zz.set_text(c, s)\n"
                             "    c\n"
                             "  }\n"
                             "  def emit_child() {\n"
                             "    let node := in_node\n"
                             "    let nk := zz.text_of(node)\n"
                             "    dbg := nk\n"
                             "  }\n"
                             "  def emit_parent() {\n"
                             "    let node := in_node\n"
                             "    let lopt := link_of(node, \"d.grab\")\n"
                             "    let lnode := lopt!\n"
                             "    in_node := lnode\n"
                             "    emit_child()\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    let parent := tcell(\"binary\")\n"
                             "    let child := tcell(\"lit.int\")\n"
                             "    set_link(parent, \"d.grab\", child)\n"
                             "    in_node := parent\n"
                             "    emit_parent()\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "dbg", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(val);
  const auto rendered = h.ctx.core.render(*val);
  ASSERT_TRUE(rendered.has_value());
  const auto *str = std::get_if<std::string>(&*rendered);
  ASSERT_NE(str, nullptr);
  EXPECT_EQ(*str, "lit.int");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaSpineLetFromAgentCell) {
  // emit_expr snapshots each operand's result cell with `let lout := xo`
  // (def spine let ← agent-var Cell) before the sibling recursion
  // overwrites xo. Probe that direction end-to-end: emit_child writes a
  // marker text cell into xo; emit_parent does `let lout := xo`, hands it
  // back through in_node, and a grandchild reads its text. "MARK" proves
  // the spine-let←agent-var snapshot preserves the cellref for reuse.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var in_node: Cell := agent_cell()\n"
                             "  var xo: Cell := agent_cell()\n"
                             "  var dbg: Str := \"\"\n"
                             "  def tcell(s: Str): Cell {\n"
                             "    let c := make_cell(\"\")\n"
                             "    zz.set_text(c, s)\n"
                             "    c\n"
                             "  }\n"
                             "  def emit_grandchild() {\n"
                             "    let node := in_node\n"
                             "    let nk := zz.text_of(node)\n"
                             "    dbg := nk\n"
                             "  }\n"
                             "  def emit_child() {\n"
                             "    xo := tcell(\"MARK\")\n"
                             "  }\n"
                             "  def emit_parent() {\n"
                             "    emit_child()\n"
                             "    let lout := xo\n"
                             "    in_node := lout\n"
                             "    emit_grandchild()\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    in_node := agent_cell()\n"
                             "    emit_parent()\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "dbg", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(val);
  const auto rendered = h.ctx.core.render(*val);
  ASSERT_TRUE(rendered.has_value());
  const auto *str = std::get_if<std::string>(&*rendered);
  ASSERT_NE(str, nullptr);
  EXPECT_EQ(*str, "MARK");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaSelfRecursionProbe) {
  // Does .vagent support a def calling itself? Stdlib only exercises
  // MUTUAL recursion (lower_stream<->lower_line). emit_expr needs true
  // self-recursion for AST descent; if the member:call self-edge loops or
  // mis-resolves, recursive emission is blocked at the language level.
  // probe(n) recurses n-1 until n<=0, bumping depth each entry; depth==6
  // proves 6 nested self-frames ran and returned.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var depth: Int := 0\n"
                             "  def probe(n: Int) {\n"
                             "    depth := depth + 1\n"
                             "    if n > 0 then {\n"
                             "      probe(n - 1)\n"
                             "    }\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    probe(5)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  const auto outcome = exec(h.execution("Probe"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena = h.ctx.arena;
  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "depth", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.asInt64(*val).value_or(-1), 6);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaSelfRecursionCellProbe) {
  // Self-recursion carrying a Cell through the agent-var channel: emit_expr
  // reads in_node, and on "binary" follows d.grab into in_node and calls
  // itself. root -> lit.int should trace "binary;lit.int;" at depth 2.
  // This pins that a single recursive descent works; a second operand
  // recursion (d.step sibling) corrupts the shared agent-var records —
  // the storeVarRef/member:call interaction recursive emission must fix.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var in_node: Cell := agent_cell()\n"
                             "  var depth: Int := 0\n"
                             "  var dbg: Str := \"\"\n"
                             "  def tcell(s: Str): Cell {\n"
                             "    let c := make_cell(\"\")\n"
                             "    zz.set_text(c, s)\n"
                             "    c\n"
                             "  }\n"
                             "  def emit_expr() {\n"
                             "    depth := depth + 1\n"
                             "    let node := in_node\n"
                             "    let nk := zz.text_of(node)\n"
                             "    dbg := dbg ++ nk ++ \";\"\n"
                             "    if nk == \"binary\" & depth < 6 then {\n"
                             "      let lopt := link_of(node, \"d.grab\")\n"
                             "      let lnode := lopt!\n"
                             "      in_node := lnode\n"
                             "      emit_expr()\n"
                             "    }\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    let root := tcell(\"binary\")\n"
                             "    let llit := tcell(\"lit.int\")\n"
                             "    set_link(root, \"d.grab\", llit)\n"
                             "    in_node := root\n"
                             "    emit_expr()\n"
                             "  }\n"
                             "}\n"
                             "\n");
  ASSERT_TRUE(image);
  const auto outcome = exec(h.execution("Probe"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena        = h.ctx.arena;
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    EXPECT_TRUE(rec) << name;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    EXPECT_TRUE(val);
    const auto r = h.ctx.core.render(*val);
    EXPECT_TRUE(r.has_value());
    return *r;
  };
  const auto depthV  = readVar("depth");
  const auto *depthI = std::get_if<std::int64_t>(&depthV);
  ASSERT_NE(depthI, nullptr);
  EXPECT_EQ(*depthI, 2);
  const auto dbgV    = readVar("dbg");
  const auto *dbgStr = std::get_if<std::string>(&dbgV);
  ASSERT_NE(dbgStr, nullptr);
  EXPECT_EQ(*dbgStr, "binary;lit.int;");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaSelfRecursionCellTwoChildProbe) {
  // Two-child recursive AST descent. The guard verdict rides a spine-local
  // `let nk2 := nk` — member:call save/restores spine lets per activation,
  // so each frame's `nk2 == "binary"` stays stable across the recursive
  // calls. A shared agent-var guard would re-read the child's overwrite and
  // skip every member after the first member:call. in_node/lnode_s/rnode_s
  // are agent vars (stateSide, durable) carrying the Cell channel.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var in_node: Cell := agent_cell()\n"
                             "  var lnode_s: Cell := agent_cell()\n"
                             "  var rnode_s: Cell := agent_cell()\n"
                             "  var nk: Str := \"\"\n"
                             "  var depth: Int := 0\n"
                             "  var dbg: Str := \"\"\n"
                             "  def tcell(s: Str): Cell {\n"
                             "    let c := make_cell(\"\")\n"
                             "    zz.set_text(c, s)\n"
                             "    c\n"
                             "  }\n"
                             "  def emit_expr() {\n"
                             "    nk := zz.text_of(in_node)\n"
                             "    let nk2 := nk\n"
                             "    depth := depth + 1\n"
                             "    dbg := dbg ++ nk ++ \";\"\n"
                             "    if nk2 == \"binary\" & depth < 6 then {\n"
                             "      let lopt := link_of(in_node, \"d.grab\")\n"
                             "      lnode_s := lopt!\n"
                             "      let ropt := link_of(lnode_s, \"d.step\")\n"
                             "      rnode_s := ropt!\n"
                             "      in_node := lnode_s\n"
                             "      emit_expr()\n"
                             "      in_node := rnode_s\n"
                             "      emit_expr()\n"
                             "    }\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    let root := tcell(\"binary\")\n"
                             "    let llit := tcell(\"lit.int\")\n"
                             "    let rlit := tcell(\"lit.int\")\n"
                             "    set_link(root, \"d.grab\", llit)\n"
                             "    set_link(llit, \"d.step\", rlit)\n"
                             "    in_node := root\n"
                             "    emit_expr()\n"
                             "  }\n"
                             "}\n"
                             "\n");
  ASSERT_TRUE(image);
  const auto outcome = exec(h.execution("Probe"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena        = h.ctx.arena;
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    EXPECT_TRUE(rec) << name;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    EXPECT_TRUE(val);
    const auto r = h.ctx.core.render(*val);
    EXPECT_TRUE(r.has_value());
    return *r;
  };
  const auto depthV  = readVar("depth");
  const auto *depthI = std::get_if<std::int64_t>(&depthV);
  ASSERT_NE(depthI, nullptr);
  const auto dbgV    = readVar("dbg");
  const auto *dbgStr = std::get_if<std::string>(&dbgV);
  ASSERT_NE(dbgStr, nullptr);
  // binary + two lit.int leaves = three frames.
  EXPECT_EQ(*depthI, 3);
  EXPECT_EQ(*dbgStr, "binary;lit.int;lit.int;");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitExprRecursiveBinary) {
  // Recursive emit_expr emitting a runnable fragment for a NESTED
  // expression mixing compound binary operands, a unary node, and a
  // comparison root: (2 + 3) < -(4 + 5) = false. Unary minus lowers to
  // Sub(0, operand); '<' lowers to the Lt opcode yielding Bool.
  // The AST is REAL parser output — parseSourceToR1 lowers the source to
  // R1 cells bound into in_node through a storeVarRef-equivalent varslot
  // write after a Warmup exec — not a hand-built synthetic tree, so this
  // proves emit_expr reads the actual d.name/d.grab/d.step layout the
  // parser emits.
  // The two sibling subtrees interleave on the result stack — the left
  // subtree's cells must survive the right subtree's pushes — which is
  // the harder case for the d.step cell-stack discipline than a single
  // nested right operand. emit_expr is pure traversal+dispatch:
  // lit.int delegates to emit_lit (payload → xo value cell), binary recurses
  // both operands then delegates to emit_op, which mints the operator DAG
  // (Add/Sub/Mul/Div/Mod and the Eq/Neq/Lt/Lte/Gt/Gte comparisons) between
  // the lres/rres result cells and the
  // Value→Return epilogue — the emit_binary shape, but the operands arrive
  // by recursion. emit_op then register()s the head into a Code and run()s
  // it eagerly, so xo holds a concrete value cell a parent can consume.
  //
  // Shared agent vars can't carry per-frame state across recursion (an
  // inner frame overwrites lres/rres/opcname before the parent reads them),
  // and spine-let→agent-var copies drop cellref relocation marks. The fix
  // is a single d.step cell stack (xstack): push_result links each result
  // cell's d.step to the current head. A binary node pushes its op-name
  // cell FIRST (xo := make_cell(opcname); push_result()), then its two
  // children each net-push one result — post-order means that after the
  // operand pops the node's own op-name cell is on top, popped via
  // value_of(xstack). LIFO order matches the traversal, and cells (not
  // scalars) preserve identity across member:call frames. Splitting
  // fragment-building into non-recursive defs keeps each activation's
  // spine-let count low. A node kind's post-recursion members must be
  // guarded only by spine-locals (nk2), never a shared agent var like
  // opname: `if cond then {…}` lowers each statement as its own
  // re-guarded member, so an operand's recursion that clobbers opname
  // would re-fail the guard and skip emit_op. match (not if) sets
  // opcname before recursion for that reason. emit_op declares
  // result_type Bool for the comparison ops (Eq/Neq/Lt/Lte/Gt/Gte) and
  // Int otherwise. An ident node carries no value of its own — a resolve
  // pass would annotate it — so the probe pre-links each ident's d.grab to
  // a bound value cell and emit_expr's ident arm pushes that cell as the
  // operand (no emit-time name lookup, which Str-typed clause guards can't
  // express). runFragment(xhead) yields 90.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\n"
              "import std:meta\n"
              "import std:zigzag as zz\n"
              "event Warmup\n"
              "event Probe\n"
              "agent A {\n"
              "  var in_node: Cell := agent_cell()\n"
              "  var xo: Cell := agent_cell()\n"
              "  var lres: Cell := agent_cell()\n"
              "  var rres: Cell := agent_cell()\n"
              "  var xstack: Cell := agent_cell()\n"
              "  var xnostack: Cell := agent_cell()\n"
              "  var lnode_s: Cell := agent_cell()\n"
              "  var rnode_s: Cell := agent_cell()\n"
              "  var xhead: Opt<Cell> := none\n"
              "  var nk: Str := \"\"\n"
              "  var opname: Str := \"\"\n"
              "  var opcname: Str := \"\"\n"
              "  var payload: Str := \"\"\n"
              "  var ival: Int := 0\n"
              "  var depth: Int := 0\n"
              "  var dbg: Str := \"\"\n"
              "  var optrace: Str := \"\"\n"
              "  def emit_expr() {\n"
              "    nk := zz.text_of(in_node)\n"
              "    let nk2 := nk\n"
              "    depth := depth + 1\n"
              "    dbg := dbg ++ nk ++ \";\"\n"
              "    if nk2 == \"lit.int\" | nk2 == \"lit.str\" | nk2 == "
              "\"lit.bool\" then {\n"
              "      emit_lit()\n"
              "    }\n"
              "    if nk2 == \"binary\" & depth < 20 then {\n"
              "      let oopt := link_of(in_node, \"d.name\")\n"
              "      opname := value_of(oopt!)\n"
              "      opcname := match opname with {\n"
              "        \"+\" => \"Add\"\n"
              "        \"++\" => \"Add\"\n"
              "        \"-\" => \"Sub\"\n"
              "        \"*\" => \"Mul\"\n"
              "        \"/\" => \"Div\"\n"
              "        \"%\" => \"Mod\"\n"
              "        \"==\" => \"Eq\"\n"
              "        \"!=\" => \"Neq\"\n"
              "        \"<\" => \"Lt\"\n"
              "        \"<=\" => \"Lte\"\n"
              "        \">\" => \"Gt\"\n"
              "        \">=\" => \"Gte\"\n"
              "        _ => \"Add\"\n"
              "      }\n"
              "      xo := make_cell(opcname)\n"
              "      push_result()\n"
              "      let lopt := link_of(in_node, \"d.grab\")\n"
              "      lnode_s := lopt!\n"
              "      let ropt := link_of(lnode_s, \"d.step\")\n"
              "      rnode_s := ropt!\n"
              "      set_link(rnode_s, \"d.spin\", xnostack)\n"
              "      xnostack := rnode_s\n"
              "      set_link(lnode_s, \"d.spin\", xnostack)\n"
              "      xnostack := lnode_s\n"
              "      in_node := xnostack\n"
              "      xnostack := link_or(xnostack, \"d.spin\", agent_cell())\n"
              "      emit_expr()\n"
              "      in_node := xnostack\n"
              "      xnostack := link_or(xnostack, \"d.spin\", agent_cell())\n"
              "      emit_expr()\n"
              "      rres := xstack\n"
              "      xstack := link_or(xstack, \"d.step\", agent_cell())\n"
              "      lres := xstack\n"
              "      xstack := link_or(xstack, \"d.step\", agent_cell())\n"
              "      opcname := value_of(xstack)\n"
              "      xstack := link_or(xstack, \"d.step\", agent_cell())\n"
              "      emit_op()\n"
              "    }\n"
              "    if nk2 == \"unary\" & depth < 20 then {\n"
              "      let oopt := link_of(in_node, \"d.name\")\n"
              "      opname := value_of(oopt!)\n"
              "      opcname := match opname with {\n"
              "        \"-\" => \"Sub\"\n"
              "        _ => \"Sub\"\n"
              "      }\n"
              "      xo := make_cell(opcname)\n"
              "      push_result()\n"
              "      xo := make_cell(0)\n"
              "      push_result()\n"
              "      let copt := link_of(in_node, \"d.grab\")\n"
              "      in_node := copt!\n"
              "      emit_expr()\n"
              "      rres := xstack\n"
              "      xstack := link_or(xstack, \"d.step\", agent_cell())\n"
              "      lres := xstack\n"
              "      xstack := link_or(xstack, \"d.step\", agent_cell())\n"
              "      opcname := value_of(xstack)\n"
              "      xstack := link_or(xstack, \"d.step\", agent_cell())\n"
              "      emit_op()\n"
              "    }\n"
              "    if nk2 == \"ident\" & depth < 20 then {\n"
              "      let bopt := link_of(in_node, \"d.grab\")\n"
              "      xo := bopt!\n"
              "      push_result()\n"
              "    }\n"
              "  }\n"
              "  def emit_lit() {\n"
              "    let lnk := zz.text_of(in_node)\n"
              "    let popt := link_of(in_node, \"d.name\")\n"
              "    let pcell := popt!\n"
              "    payload := value_of(pcell)\n"
              "    if lnk == \"lit.int\" then {\n"
              "      ival := str_to_int(payload) ?? 0\n"
              "      xo := make_cell(ival)\n"
              "    }\n"
              "    if lnk == \"lit.str\" then {\n"
              "      xo := make_cell(payload)\n"
              "    }\n"
              "    if lnk == \"lit.bool\" then {\n"
              "      ival := match payload with {\n"
              "        \"true\" => 1\n"
              "        _ => 0\n"
              "      }\n"
              "      xo := make_cell(ival == 1)\n"
              "    }\n"
              "    push_result()\n"
              "  }\n"
              "  def push_result() {\n"
              "    set_link(xo, \"d.step\", xstack)\n"
              "    xstack := xo\n"
              "  }\n"
              "  def emit_op() {\n"
              "    optrace := optrace ++ opcname ++ \";\"\n"
              "    let bdst := make_cell(0)\n"
              "    let baopt := mint_op(opcname)\n"
              "    let baop := baopt ?? agent_cell()\n"
              "    op_bind_in(baop, lres)\n"
              "    op_bind_in(baop, rres)\n"
              "    op_bind_out(baop, bdst)\n"
              "    let bprod := make_cell(false)\n"
              "    let bzero := make_cell(0)\n"
              "    let bmone := make_cell(-1)\n"
              "    let btv := make_cell(true)\n"
              "    let btsucc := make_cell(0)\n"
              "    let bvopt := mint_op(\"Value\")\n"
              "    let bvop := bvopt ?? agent_cell()\n"
              "    let bropt := mint_op(\"Return\")\n"
              "    let brop := bropt ?? agent_cell()\n"
              "    op_bind_in(bvop, bprod)\n"
              "    op_bind_in(bvop, bzero)\n"
              "    op_bind_in(bvop, bmone)\n"
              "    op_bind_in(bvop, btv)\n"
              "    op_bind_out(bvop, btsucc)\n"
              "    set_link(baop, \"d.spin\", bvop)\n"
              "    set_link(bvop, \"d.spin\", brop)\n"
              "    let bspec := make_cell(\"frag\")\n"
              "    let beb := make_cell(baop)\n"
              "    let brb := make_cell(bdst)\n"
              "    let bpb := make_cell(bprod)\n"
              "    let rt := match opcname with {\n"
              "      \"Eq\" => \"Bool\"\n"
              "      \"Neq\" => \"Bool\"\n"
              "      \"Lt\" => \"Bool\"\n"
              "      \"Lte\" => \"Bool\"\n"
              "      \"Gt\" => \"Bool\"\n"
              "      \"Gte\" => \"Bool\"\n"
              "      _ => \"Int\"\n"
              "    }\n"
              "    let btb := make_cell(rt)\n"
              "    let bub := make_cell(1)\n"
              "    let bcb := make_cell(1)\n"
              "    set_var(bspec, \"entry\", beb)\n"
              "    set_var(bspec, \"result_slot\", brb)\n"
              "    set_var(bspec, \"produced_slot\", bpb)\n"
              "    set_var(bspec, \"result_type\", btb)\n"
              "    set_var(bspec, \"pure\", bub)\n"
              "    set_var(bspec, \"closed\", bcb)\n"
              "    let br0 := make_cell(lres)\n"
              "    set_link(bspec, \"d.refs\", br0)\n"
              "    let br1 := make_cell(rres)\n"
              "    set_link(br0, \"d.step\", br1)\n"
              "    let br2 := make_cell(bdst)\n"
              "    set_link(br1, \"d.step\", br2)\n"
              "    let br3 := make_cell(baop)\n"
              "    set_link(br2, \"d.step\", br3)\n"
              "    let br4 := make_cell(lres)\n"
              "    set_link(br3, \"d.step\", br4)\n"
              "    let br5 := make_cell(rres)\n"
              "    set_link(br4, \"d.step\", br5)\n"
              "    let br6 := make_cell(bdst)\n"
              "    set_link(br5, \"d.step\", br6)\n"
              "    let br7 := make_cell(bprod)\n"
              "    set_link(br6, \"d.step\", br7)\n"
              "    let br8 := make_cell(bzero)\n"
              "    set_link(br7, \"d.step\", br8)\n"
              "    let br9 := make_cell(bmone)\n"
              "    set_link(br8, \"d.step\", br9)\n"
              "    let br10 := make_cell(btv)\n"
              "    set_link(br9, \"d.step\", br10)\n"
              "    let br11 := make_cell(btsucc)\n"
              "    set_link(br10, \"d.step\", br11)\n"
              "    let br12 := make_cell(bvop)\n"
              "    set_link(br11, \"d.step\", br12)\n"
              "    let br13 := make_cell(bprod)\n"
              "    set_link(br12, \"d.step\", br13)\n"
              "    let br14 := make_cell(bzero)\n"
              "    set_link(br13, \"d.step\", br14)\n"
              "    let br15 := make_cell(bmone)\n"
              "    set_link(br14, \"d.step\", br15)\n"
              "    let br16 := make_cell(btv)\n"
              "    set_link(br15, \"d.step\", br16)\n"
              "    let br17 := make_cell(btsucc)\n"
              "    set_link(br16, \"d.step\", br17)\n"
              "    let br18 := make_cell(brop)\n"
              "    set_link(br17, \"d.step\", br18)\n"
              "    let bhopt := build_fragment(bspec)\n"
              "    let bh := bhopt!\n"
              "    let valid_ok := validate(bh)\n"
              "    let codeopt := register(bh)\n"
              "    xhead := bhopt\n"
              "    let cres := run(codeopt!)\n"
              "    xo := make_cell(cres)\n"
              "    push_result()\n"
              "  }\n"
              "  on Warmup {\n"
              "  }\n"
              "  on Probe {\n"
              "    emit_expr()\n"
              "  }\n"
              "}\n"
              "\n");
  ASSERT_TRUE(image);
  // Feed emit_expr a REAL parsed AST rather than hand-built cells:
  // parseSourceToR1 lowers "(x+10)*(y-2)" into the same R1 layout
  // (d.name/d.grab/d.step) the synthetic probes used.
  auto r1Root = parseSourceToR1(h.ctx.arena, h.ctx.core, "(x+10)*(y-2)");
  ASSERT_TRUE(r1Root.has_value()) << r1Root.error();
  // ident nodes arrive unresolved — d.name holds only the variable name.
  // A resolve pass would annotate each with its binding; here we stand in
  // for it by linking every ident's d.grab to a value cell (x=5, y=8), the
  // same shape runInlangEmitter's env map produces for the C++ path, so
  // emit_expr's ident arm can be exercised end-to-end.
  {
    const auto &dims                        = h.ctx.core.dims();
    std::function<void(CellRef)> bindIdents = [&](CellRef node) {
      if (node == noCell || !h.ctx.arena.contains(node)) return;
      if (h.ctx.arena.textOf(node) == "ident") {
        const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
        const auto name =
            nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
        const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
        zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                               h.ctx.arena.makeScalarCell(v)));
      }
      CellRef child = noCell;
      if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward))
        child = *c;
      while (child != noCell && h.ctx.arena.contains(child)) {
        // visitNode recurses into the child's own d.grab/d.step subtree;
        // the d.step hop here only walks this node's sibling chain.
        bindIdents(child);
        child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
      }
    };
    bindIdents(*r1Root);
  }
  // Initialize runs once on the first exec turn, so a Warmup pass lands
  // the var initializers (in_node := agent_cell()) before we overwrite
  // in_node — a later Probe then reads the seeded root, not the init.
  auto warm = exec(h.execution("Warmup"), h.ctx);
  ASSERT_TRUE(warm) << "warmup error=" << static_cast<int>(warm.error());
  // storeVarRef's varslot write: a Cell var's holder carries the referent
  // dense-id plus the d.mesh.relocation "cell" mark .vagent reads as a
  // ref — replicate it so in_node binds r1Root exactly as `in_node := c`
  // would have.
  const auto irec =
      varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
  ASSERT_TRUE(irec.has_value());
  const auto iholder =
      h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(iholder.has_value());
  ASSERT_TRUE(h.ctx.core
                  .writeValue(*iholder, 0, std::nullopt,
                              CellValue{zigzag::vortex::CellReference{*r1Root}})
                  .has_value());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
    zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                           h.ctx.arena.makeCell("cell")));
  const auto outcome = exec(h.execution("Probe"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena = h.ctx.arena;

  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    EXPECT_TRUE(rec) << name;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    EXPECT_TRUE(val);
    const auto r = h.ctx.core.render(*val);
    EXPECT_TRUE(r.has_value());
    return *r;
  };
  const auto depthV  = readVar("depth");
  const auto *depthI = std::get_if<std::int64_t>(&depthV);
  ASSERT_NE(depthI, nullptr);
  const auto dbgV    = readVar("dbg");
  const auto *dbgStr = std::get_if<std::string>(&dbgV);
  ASSERT_NE(dbgStr, nullptr);
  // (x+10)*(y-2): root binary(*), compound binary left/right each holding
  // an ident + lit.int — seven frames, preorder.
  EXPECT_EQ(*depthI, 7);
  EXPECT_EQ(*dbgStr, "binary;binary;ident;lit.int;binary;ident;lit.int;");
  const auto opV    = readVar("optrace");
  const auto *opStr = std::get_if<std::string>(&opV);
  ASSERT_NE(opStr, nullptr);
  EXPECT_EQ(*opStr, "Add;Sub;Mul;");

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const CellRef head = readOptCellVar("xhead");
  EXPECT_NE(head, noCell);
  EXPECT_NE(head, h.ctx.core.noneCell());
  const auto out = meta.runFragment(head, {});
  EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
  ASSERT_TRUE(out.result.has_value());
  const auto *i = std::get_if<std::int64_t>(&*out.result);
  ASSERT_NE(i, nullptr) << "expected int result";
  EXPECT_EQ(*i, 90);
  // xo holds the eagerly-evaluated root result cell:
  // (x + 10) * (y - 2) with x=5, y=8 → 15 * 6 = 90 (Int).
  const CellRef xcell = readOptCellVar("xo");
  ASSERT_NE(xcell, noCell);
  const auto xrender = h.ctx.core.render(xcell);
  ASSERT_TRUE(xrender.has_value());
  const auto *xi = std::get_if<std::int64_t>(&*xrender);
  ASSERT_NE(xi, nullptr) << "xo cell did not render int";
  EXPECT_EQ(*xi, 90);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterModuleCompilesRealAst) {
  // The emit_expr recursion proven inline in StdMetaEmitExprRecursiveBinary,
  // now a real stdlib module: stdlib/expr_emitter.vagent's ExprEmitter agent
  // is loaded from disk, fed a parseSourceToR1 AST, and its EmitExpr event
  // must lower it to a runnable fragment. The expression
  // "if max(x, y) > 6 then x + 10 else y * 2" exercises the if arm's
  // emit-time fold — the eager model runs the condition's fragment during
  // emission, reads the concrete Bool, and emits only the taken branch —
  // over a call, a comparison, and compound arithmetic with resolver-bound
  // idents, yielding max(5, 8) > 6 → x + 10 = 15.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  auto r1Root = parseSourceToR1(h.ctx.arena, h.ctx.core,
                                "if max(x, y) > 6 then x + 10 else y * 2");
  ASSERT_TRUE(r1Root.has_value()) << r1Root.error();
  {
    const auto &dims                        = h.ctx.core.dims();
    std::function<void(CellRef)> bindIdents = [&](CellRef node) {
      if (node == noCell || !h.ctx.arena.contains(node)) return;
      if (h.ctx.arena.textOf(node) == "ident") {
        const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
        const auto name =
            nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
        const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
        zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                               h.ctx.arena.makeScalarCell(v)));
      }
      CellRef child = noCell;
      if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward))
        child = *c;
      while (child != noCell && h.ctx.arena.contains(child)) {
        bindIdents(child);
        child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
      }
    };
    bindIdents(*r1Root);
  }

  // The module declares no Warmup event, so the first EmitExpr exec is the
  // Initialize turn: it lands the `in_node := agent_cell()` initializer
  // (agent_cell matches no node kind, so emit_expr is a no-op) before we
  // overwrite in_node — the second exec then reads the seeded root.
  auto first = exec(h.execution("EmitExpr"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto irec =
      varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
  ASSERT_TRUE(irec.has_value());
  const auto iholder =
      h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(iholder.has_value());
  ASSERT_TRUE(h.ctx.core
                  .writeValue(*iholder, 0, std::nullopt,
                              CellValue{zigzag::vortex::CellReference{*r1Root}})
                  .has_value());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
    zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                           h.ctx.arena.makeCell("cell")));
  auto outcome = exec(h.execution("EmitExpr"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena = h.ctx.arena;

  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    EXPECT_TRUE(rec) << name;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    EXPECT_TRUE(val);
    const auto r = h.ctx.core.render(*val);
    EXPECT_TRUE(r.has_value());
    return *r;
  };
  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };

  const auto dbgV    = readVar("dbg");
  const auto *dbgStr = std::get_if<std::string>(&dbgV);
  ASSERT_NE(dbgStr, nullptr);
  EXPECT_EQ(*dbgStr,
            "if;binary;call;ident;ident;lit.int;lit.int;binary;ident;lit.int;");
  const auto opV    = readVar("optrace");
  const auto *opStr = std::get_if<std::string>(&opV);
  ASSERT_NE(opStr, nullptr);
  EXPECT_EQ(*opStr, "Max;Gt;Add;");

  const CellRef head = readOptCellVar("xhead");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto out = meta.runFragment(head, {});
  EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
  ASSERT_TRUE(out.result.has_value());
  const auto *n = std::get_if<std::int64_t>(&*out.result);
  ASSERT_NE(n, nullptr) << "expected int result";
  EXPECT_EQ(*n, 15);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterIfSelectsElseBranch) {
  // The if arm's emit-time fold, else side: "if max(x, y) > 100 then
  // x + 10 else y * 2" has max(5, 8) = 8 > 100 false, so the emitter
  // must skip the then branch and emit only `y * 2` — Mul, not Add —
  // yielding 16. Confirms the d.spin else-pop selects the second staged
  // child, not just the top-of-stack then.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  auto r1Root = parseSourceToR1(h.ctx.arena, h.ctx.core,
                                "if max(x, y) > 100 then x + 10 else y * 2");
  ASSERT_TRUE(r1Root.has_value()) << r1Root.error();
  {
    const auto &dims                        = h.ctx.core.dims();
    std::function<void(CellRef)> bindIdents = [&](CellRef node) {
      if (node == noCell || !h.ctx.arena.contains(node)) return;
      if (h.ctx.arena.textOf(node) == "ident") {
        const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
        const auto name =
            nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
        const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
        zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                               h.ctx.arena.makeScalarCell(v)));
      }
      CellRef child = noCell;
      if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward))
        child = *c;
      while (child != noCell && h.ctx.arena.contains(child)) {
        bindIdents(child);
        child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
      }
    };
    bindIdents(*r1Root);
  }

  auto first = exec(h.execution("EmitExpr"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto irec =
      varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
  ASSERT_TRUE(irec.has_value());
  const auto iholder =
      h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(iholder.has_value());
  ASSERT_TRUE(h.ctx.core
                  .writeValue(*iholder, 0, std::nullopt,
                              CellValue{zigzag::vortex::CellReference{*r1Root}})
                  .has_value());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
    zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                           h.ctx.arena.makeCell("cell")));
  auto outcome = exec(h.execution("EmitExpr"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena = h.ctx.arena;

  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    EXPECT_TRUE(rec) << name;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    EXPECT_TRUE(val);
    const auto r = h.ctx.core.render(*val);
    EXPECT_TRUE(r.has_value());
    return *r;
  };
  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };

  const auto dbgV    = readVar("dbg");
  const auto *dbgStr = std::get_if<std::string>(&dbgV);
  ASSERT_NE(dbgStr, nullptr);
  EXPECT_EQ(*dbgStr,
            "if;binary;call;ident;ident;lit.int;lit.int;binary;ident;lit.int;");
  const auto opV    = readVar("optrace");
  const auto *opStr = std::get_if<std::string>(&opV);
  ASSERT_NE(opStr, nullptr);
  EXPECT_EQ(*opStr, "Max;Gt;Mul;");

  const CellRef head = readOptCellVar("xhead");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto out = meta.runFragment(head, {});
  EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
  ASSERT_TRUE(out.result.has_value());
  const auto *n = std::get_if<std::int64_t>(&*out.result);
  ASSERT_NE(n, nullptr) << "expected int result";
  EXPECT_EQ(*n, 16);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterVariableArityBuiltins) {
  // Variable-arity builtin calls: the call arm stages a uniform three
  // operand slots (fake-filling missing args with lit.int(0) dummies),
  // and emit_op re-derives the bind count from the opcode name so each
  // op's input wing matches the Vortex arity table. Every expression is
  // lowered by the real stdlib/expr_emitter.vagent module against a
  // parseSourceToR1 AST and executed through runFragment; nested
  // mixed-arity calls (abs inside min, abs inside clamp) prove the
  // arity-agnostic staging survives operand recursion.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      // `n` stands in for an Opt's none arm: it binds a reference to
      // noneCell, which #OPT_IS_SOME and #OPT_COALESCE compare against.
      if (name == "t") {
        // `t` stands in for a term/record cell: the ident binds a
        // reference to the term cell, so `t.x` lowers to
        // Find(termCell,"x") walking term's +d.step members for the
        // +d.name-matched member's rendered value. Members cover an
        // Int (x=42), a Str (y="hi"), a nested term reached through a
        // ref-box member (sub → a cell whose own +d.step holds
        // name="deep"), and leave "missing" absent so Find's false
        // no-member channel is exercised too.
        xanadu::vagent::TermBuilder subBuilder{h.ctx.core, "Sub"};
        subBuilder.field("name", h.ctx.arena.makeCell("deep"));
        const auto sub = subBuilder.build();
        xanadu::vagent::TermBuilder termBuilder{h.ctx.core, "Term"};
        termBuilder.field("x", h.ctx.arena.makeScalarCell(std::int64_t{42}));
        termBuilder.field("y", h.ctx.arena.makeCell("hi"));
        termBuilder.field("sub",
                          zigzag::vortex::makeReferenceCell(
                              h.ctx.arena, zigzag::vortex::CellReference{sub}));
        const auto term = termBuilder.build();
        zigzag::expectWritten(h.ctx.arena.link(
            node, dims.grab, Posward,
            zigzag::vortex::makeReferenceCell(
                h.ctx.arena, zigzag::vortex::CellReference{term})));
      } else if (name == "n") {
        // none is a reference to the canonical none cell.
        zigzag::expectWritten(h.ctx.arena.link(
            node, dims.grab, Posward,
            zigzag::vortex::makeReferenceCell(
                h.ctx.arena,
                zigzag::vortex::CellReference{h.ctx.core.noneCell()})));
      } else {
        const std::int64_t v = name == "x" ? 5 : name == "y" ? 8 : 0;
        zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                               h.ctx.arena.makeScalarCell(v)));
      }
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  // The module declares no Warmup event, so the first EmitExpr exec is the
  // Initialize turn landing the in_node initializer before real seeds.
  auto first = exec(h.execution("EmitExpr"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");

  struct RunOut {
    std::string optrace;
    std::string dbg;
    std::optional<CellValue> result;
    std::string error;
  };
  auto runOne = [&](const std::string &src) -> RunOut {
    RunOut ro;
    auto root = parseSourceToR1(h.ctx.arena, h.ctx.core, src);
    if (!root.has_value()) {
      ro.error = root.error();
      return ro;
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
    if (!irec) {
      ro.error = "no in_node record";
      return ro;
    }
    const auto iholder =
        h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
    if (!iholder) {
      ro.error = "no in_node holder";
      return ro;
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ro.error = "writeValue failed";
      return ro;
    }
    if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                             h.ctx.arena.makeCell("cell")));
    auto oc = exec(h.execution("EmitExpr"), h.ctx);
    auto execErr =
        oc ? std::string{}
           : "exec failed code=" + std::to_string(static_cast<int>(oc.error()));
    auto &arena        = h.ctx.arena;
    const auto readVar = [&](const char *name) -> CellValue {
      const auto rec =
          varsRecord(arena, h.ctx.core, image->agentCell, name, false);
      if (!rec) return CellValue{std::string{}};
      const auto val =
          arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
      if (!val) return CellValue{std::string{}};
      const auto r = h.ctx.core.render(*val);
      return r ? *r : CellValue{std::string{}};
    };
    const auto readCellVar = [&](std::string_view name) -> CellRef {
      const auto rec =
          varsRecord(arena, h.ctx.core, image->agentCell, name, false);
      if (!rec) return noCell;
      const auto val =
          arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
      if (!val) return noCell;
      // A cell value is a typed reference to its cell.
      if (const auto ref = arena.handleTarget(*val)) return *ref;
      const auto pos = arena.asInt64(*val);
      return pos ? static_cast<CellRef>(*pos) : noCell;
    };
    const auto opV = readVar("optrace");
    if (const auto *s = std::get_if<std::string>(&opV)) ro.optrace = *s;
    const auto dbgV = readVar("dbg");
    if (const auto *s = std::get_if<std::string>(&dbgV)) ro.dbg = *s;
    if (!execErr.empty()) {
      ro.error = execErr + " optrace=" + ro.optrace + " dbg=" + ro.dbg;
      return ro;
    }
    const CellRef head = readCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ro.error = "no xhead";
      return ro;
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ro.error = binds.error();
      return ro;
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    const auto out = meta.runFragment(head, {});
    if (out.refusal != MetaRunOutcome::Refusal::None) {
      ro.error = out.detail;
      return ro;
    }
    ro.result = out.result;
    return ro;
  };

  const auto expectInt = [&](const char *src, const char *ops,
                             std::int64_t want) {
    const auto ro = runOne(src);
    ASSERT_TRUE(ro.error.empty()) << src << ": " << ro.error;
    EXPECT_EQ(ro.optrace, ops) << src;
    ASSERT_TRUE(ro.result.has_value()) << src;
    const auto *n = std::get_if<std::int64_t>(&*ro.result);
    ASSERT_NE(n, nullptr) << src << " expected int result, got variant " << ro.result->index();
    EXPECT_EQ(*n, want) << src;
  };
  const auto expectStr = [&](const char *src, const char *ops,
                             const std::string &want) {
    const auto ro = runOne(src);
    ASSERT_TRUE(ro.error.empty()) << src << ": " << ro.error;
    EXPECT_EQ(ro.optrace, ops) << src;
    ASSERT_TRUE(ro.result.has_value()) << src;
    const auto *s = std::get_if<std::string>(&*ro.result);
    ASSERT_NE(s, nullptr) << src << " expected string result, got variant " << ro.result->index();
    EXPECT_EQ(*s, want) << src;
  };
  // A host call that yields a List<Int> — #RANGE_LIST — returns the list
  // head as a typed cell reference, so the elements are read back off the
  // step-dim rank rather than compared as a scalar.
  const auto expectList = [&](const char *src, const char *ops,
                              const std::vector<std::int64_t> &want) {
    const auto ro = runOne(src);
    ASSERT_TRUE(ro.error.empty()) << src << ": " << ro.error;
    EXPECT_EQ(ro.optrace, ops) << src;
    ASSERT_TRUE(ro.result.has_value()) << src;
    const auto *head =
        std::get_if<zigzag::vortex::CellReference>(&*ro.result);
    ASSERT_NE(head, nullptr) << src << " expected list ref result";
    const auto step = h.ctx.core.dims().step;
    std::vector<std::int64_t> got;
    for (const CellRef cell : zigzag::rank(h.ctx.arena, head->cell, step)) {
      const auto v = h.ctx.core.render(cell);
      ASSERT_TRUE(v.has_value()) << src << " unrenderable list element";
      const auto *iv = std::get_if<std::int64_t>(&*v);
      ASSERT_NE(iv, nullptr) << src << " non-int list element";
      got.push_back(*iv);
    }
    EXPECT_EQ(got, want) << src;
  };
  const auto expectBool = [&](const char *src, const char *ops, bool want) {
    const auto ro = runOne(src);
    ASSERT_TRUE(ro.error.empty()) << src << ": " << ro.error;
    EXPECT_EQ(ro.optrace, ops) << src;
    ASSERT_TRUE(ro.result.has_value()) << src;
    const auto *b = std::get_if<bool>(&*ro.result);
    ASSERT_NE(b, nullptr) << src << " expected bool result, got variant " << ro.result->index();
    EXPECT_EQ(*b, want) << src;
  };
  // A read that finds nothing answers absent rather than a false flag.
  const auto expectAbsent = [&](const char *src, const char *ops) {
    const auto ro = runOne(src);
    ASSERT_TRUE(ro.error.empty()) << src << ": " << ro.error;
    EXPECT_EQ(ro.optrace, ops) << src;
    ASSERT_TRUE(ro.result.has_value()) << src;
    EXPECT_TRUE(std::holds_alternative<zigzag::vortex::Absent>(*ro.result))
        << src << " expected absent, got variant " << ro.result->index();
  };
  const auto expectDouble = [&](const char *src, const char *ops, double want) {
    const auto ro = runOne(src);
    ASSERT_TRUE(ro.error.empty()) << src << ": " << ro.error;
    EXPECT_EQ(ro.optrace, ops) << src;
    ASSERT_TRUE(ro.result.has_value()) << src;
    const auto *d = std::get_if<double>(&*ro.result);
    ASSERT_NE(d, nullptr) << src << " expected double result";
    EXPECT_DOUBLE_EQ(*d, want) << src;
  };

  // Non-call baselines through the same harness.
  expectInt("1 + 2", "Add;", 3);
  expectInt("x + y", "Add;", 13);
  expectInt("-x", "Neg;", -5);

  // Prefix `!` is force-unwrap/generation per the checker — NOT boolean
  // negation — so it lowers to the #OPT_UNWRAP_HARD host call, matching
  // compiler.cpp's prefix-`!` arm. The op degrades payload-or-none (the
  // faulting form is the postfix `x!` HardUnwrap kind, a different R1
  // node). `!5`/`!x` read the some path: a non-noneCell operand returns
  // itself. The none path is proven compositionally — `!n` yields the
  // noneCell payload, which `??` then treats as absent.
  expectInt("!5", "#OPT_UNWRAP_HARD;", 5);
  expectInt("!x", "#OPT_UNWRAP_HARD;", 5);
  expectInt("(!n) ?? 5", "#OPT_UNWRAP_HARD;#OPT_COALESCE;", 5);

  // One-input builtins → their single-operand opcodes.
  expectInt("abs(3 - 10)", "Sub;Abs;", 7);
  expectInt("str_len(\"hello\")", "StrLen;", 5);
  expectInt("str_to_int(\"42\")", "StrToInt;", 42);
  expectStr("int_to_str(42)", "IntToStr;", "42");
  expectStr("trim(\"  hi  \")", "Trim;", "hi");
  expectStr("to_lower(\"AbC\")", "ToLower;", "abc");
  expectStr("to_upper(\"aBc\")", "ToUpper;", "ABC");

  // Two-input byte_at and three-input clamp/str_slice.
  // byte_at is the 0-based primitive bridged to the VM's 1-based ByteAt:
  // Max(i,-1) clamps negatives onto the op's bounds edge and Add(+1)
  // shifts into the 1-based domain, so "abc"[2]='c'=99. An
  // out-of-range index backtracks (goal-directed `none`), which the
  // eager isolated-fragment path can't express — only in-bounds is
  // asserted here.
  expectInt("byte_at(\"abc\", 2)", "Max;Add;ByteAt;", 99);
  expectInt("byte_at(\"abc\", 0)", "Max;Add;ByteAt;", 97);
  expectInt("clamp(5, 1, 3)", "Clamp;", 3);
  // str_slice is a 0-based end-exclusive slice, not the VM's 1-based
  // closed interval: the emitter desugars it to Add(start,+1) feeding
  // StrSlice, so "hello"[1:3) = "el" — never the raw [1,3] "hel".
  expectStr("str_slice(\"hello\", 1, 3)", "Add;StrSlice;", "el");
  expectStr("str_slice(\"hello\", 0, 1)", "Add;StrSlice;", "h");
  expectStr("str_slice(\"hello\", 0, 5)", "Add;StrSlice;", "hello");

  // `bool_not` lowers to the #BOOL_NOT host call — a strict {0,1} flip
  // that accepts the int64{0,1} payloads lit.bool mints. A Bool
  // comparison operand proves it composes off a non-literal source.
  expectBool("bool_not(true)", "#BOOL_NOT;", false);
  expectBool("bool_not(false)", "#BOOL_NOT;", true);
  expectBool("bool_not(1 == 2)", "Eq;#BOOL_NOT;", true);

  // Nested mixed-arity calls: the inner call's operand count differs
  // from the outer's — the uniform three-slot staging must still bind
  // each opcode only its real inputs.
  expectInt("min(abs(x), y)", "Abs;Min;", 5);
  expectInt("clamp(x, 0, abs(y - 20))", "Sub;Abs;Clamp;", 5);
  expectInt("str_len(to_upper(\"ab\"))", "ToUpper;StrLen;", 2);

  // `??` lowers to the #OPT_COALESCE host call over the same two-operand
  // staging as binary: the opt cell renders as noneCell's int64 on none
  // (→ the fallback) or a payload int64 on some (→ the payload). `n`
  // binds to noneCell, `x` to 5 — the fallback/id arms and a nested use
  // as an Add operand prove the host op composes like any other.
  expectInt("n ?? 10", "#OPT_COALESCE;", 10);
  expectInt("x ?? 10", "#OPT_COALESCE;", 5);
  expectInt("(n ?? 3) + 1", "#OPT_COALESCE;Add;", 4);

  // `none` shares the lit.unit kindTag with `()` and is split by d.name:
  // the emitter mints the canonical noneCell payload rather than a unit
  // cell, so `none ?? x` reads as absent exactly like the bound `n`. Were
  // it lowered as `()` the coalesce would yield unit, not the fallback.
  // (A bare `none` is not exercised: a literal-only expression mints no
  // ops, so xhead is never set — the same gap every literal shares.)
  expectInt("none ?? 5", "#OPT_COALESCE;", 5);
  expectInt("(none ?? 3) + 1", "#OPT_COALESCE;Add;", 4);

  // `base?.field` (safenav) propagates none as a VALUE rather than
  // failing the goal like unwrap.soft: #OPT_IS_SOME gates, the some arm
  // #OPT_UNWRAPs then #FINDs the field, the none arm yields noneCell.
  // Eager folds the probe like `if` folds its condition. `t` binds a
  // term with x=42/y="hi"/sub members, so the some arm reads real
  // fields; `n` binds noneCell so the none arm flows through ??. A
  // missing member reads absent, and nested `?.` recurses through
  // emit_expr's base walk.
  expectInt("t?.x", "#OPT_IS_SOME;#OPT_UNWRAP;Find;", 42);
  expectStr("t?.y", "#OPT_IS_SOME;#OPT_UNWRAP;Find;", "hi");
  expectAbsent("t?.missing", "#OPT_IS_SOME;#OPT_UNWRAP;Find;");
  expectStr("t?.sub?.name",
            "#OPT_IS_SOME;#OPT_UNWRAP;Find;#OPT_IS_SOME;#OPT_UNWRAP;Find;",
            "deep");
  expectInt("(n?.x) ?? 7", "#OPT_IS_SOME;#OPT_COALESCE;", 7);

  // `lit.float` lowers through str_to_double → make_cell(double): the
  // spelling (underscores stripped, finite-checked) becomes a scalar
  // Float cell, and arithmetic promotes to double exactly like the C++
  // path. Bare `1.5` is untested for the same literal-only xhead gap
  // `none` documents, so each case rides an op — Add/Mul on two floats
  // and a nested Add·Mul chain.
  expectDouble("1.5 + 2.5", "Add;", 4.0);
  expectDouble("2.5 * 4.0", "Mul;", 10.0);
  expectDouble("(1.5 + 2.5) * 2.0", "Add;Mul;", 8.0);
  expectDouble("1_000.5 - 0.5", "Sub;", 1000.0);

  // `..`/`to` lower to #RANGE_LIST — lo, hi, and a step that fake-fills
  // to a literal 1 on the two-child form, matching the host op's own
  // default. The `by` step is the third child. Bounds may be expressions,
  // so a nested Add inside the range exercises the three-slot staging.
  expectList("1..3", "#RANGE_LIST;", {1, 2, 3});
  expectList("1 to 4", "#RANGE_LIST;", {1, 2, 3, 4});
  expectList("1 to 5 by 2", "#RANGE_LIST;", {1, 3, 5});
  expectList("(x - 4)..(x + 1)", "Sub;Add;#RANGE_LIST;", {1, 2, 3, 4, 5, 6});

  // `base.name` lowers to Find(subject, name): the subject operand's
  // int names a term cell and the op walks its +d.step rank for the
  // +d.name-matched member, yielding the member's rendered value — a
  // missing member reads absent rather than faulting.
  // `t` binds a ref-box to a term carrying x=42, y="hi", and a nested
  // sub-term reached through a ref-box member, so scalar, string,
  // missing, and nested projection are all exercised. The member name
  // rides the node's own d.name cell verbatim (no re-mint), which the
  // optrace can't distinguish — only the Find op count shows.
  expectInt("t.x", "Find;", 42);
  expectStr("t.y", "Find;", "hi");
  expectStr("t.sub.name", "Find;Find;", "deep");
  expectAbsent("t.missing", "Find;");
}

TEST(VagentExecutorTest, StdMetaExprEmitterBlockExpressions) {
  // Block expressions: `{ s1; s2; ...; sN }` lowers each statement
  // eagerly and yields the last one's value — emit_block_stmt walks
  // the d.grab→d.step child chain recursively since .vagent has no
  // loop, popping every value but the tail's. `let` yields unit (its
  // initializer is emitted for the dbg trace then discarded — bound
  // names are resolver-static), and an if whose arms are blocks now
  // lowers through the same path. Every expression is lowered by the
  // real stdlib/expr_emitter.vagent module against a parseSourceToR1
  // AST.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExpr"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");

  struct RunOut {
    std::string optrace;
    std::string dbg;
    std::optional<CellValue> result;
    std::string error;
  };
  auto runOne = [&](const std::string &src) -> RunOut {
    RunOut ro;
    auto root = parseSourceToR1(h.ctx.arena, h.ctx.core, src);
    if (!root.has_value()) {
      ro.error = root.error();
      return ro;
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
    if (!irec) {
      ro.error = "no in_node record";
      return ro;
    }
    const auto iholder =
        h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
    if (!iholder) {
      ro.error = "no in_node holder";
      return ro;
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ro.error = "writeValue failed";
      return ro;
    }
    if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                             h.ctx.arena.makeCell("cell")));
    auto oc = exec(h.execution("EmitExpr"), h.ctx);
    auto execErr =
        oc ? std::string{}
           : "exec failed code=" + std::to_string(static_cast<int>(oc.error()));
    auto &arena        = h.ctx.arena;
    const auto readVar = [&](const char *name) -> CellValue {
      const auto rec =
          varsRecord(arena, h.ctx.core, image->agentCell, name, false);
      if (!rec) return CellValue{std::string{}};
      const auto val =
          arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
      if (!val) return CellValue{std::string{}};
      const auto r = h.ctx.core.render(*val);
      return r ? *r : CellValue{std::string{}};
    };
    const auto readCellVar = [&](std::string_view name) -> CellRef {
      const auto rec =
          varsRecord(arena, h.ctx.core, image->agentCell, name, false);
      if (!rec) return noCell;
      const auto val =
          arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
      if (!val) return noCell;
      // A cell value is a typed reference to its cell.
      if (const auto ref = arena.handleTarget(*val)) return *ref;
      const auto pos = arena.asInt64(*val);
      return pos ? static_cast<CellRef>(*pos) : noCell;
    };
    const auto opV = readVar("optrace");
    if (const auto *s = std::get_if<std::string>(&opV)) ro.optrace = *s;
    const auto dbgV = readVar("dbg");
    if (const auto *s = std::get_if<std::string>(&dbgV)) ro.dbg = *s;
    if (!execErr.empty()) {
      ro.error = execErr + " optrace=" + ro.optrace + " dbg=" + ro.dbg;
      return ro;
    }
    const CellRef head = readCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ro.error = "no xhead";
      return ro;
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ro.error = binds.error();
      return ro;
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    const auto out = meta.runFragment(head, {});
    if (out.refusal != MetaRunOutcome::Refusal::None) {
      ro.error = out.detail;
      return ro;
    }
    ro.result = out.result;
    return ro;
  };

  const auto expectInt = [&](const char *src, const char *ops,
                             std::int64_t want) {
    const auto ro = runOne(src);
    ASSERT_TRUE(ro.error.empty()) << src << ": " << ro.error;
    EXPECT_EQ(ro.optrace, ops) << src << " dbg=" << ro.dbg;
    ASSERT_TRUE(ro.result.has_value()) << src;
    const auto *n = std::get_if<std::int64_t>(&*ro.result);
    ASSERT_NE(n, nullptr) << src << " expected int result, got variant " << ro.result->index();
    EXPECT_EQ(*n, want) << src << " dbg=" << ro.dbg;
  };

  // A single-statement block is just its expression.
  expectInt("{ 1 + 2 }", "Add;", 3);
  // A flat block of pure expressions yields its last statement's value;
  // the leading statements still emit (and compute eagerly) but their
  // results are discarded.
  expectInt("{ 1 + 2; 3 * 4; x + 1 }", "Add;Mul;Add;", 6);
  // Two-statement flat block — isolates sibling-chain walking from
  // nested-block recursion.
  expectInt("{ 1 + 1; x * 2 }", "Add;Mul;", 10);
  // Nested blocks: the inner block's tail value feeds the outer block's
  // discard, and blk_cur must survive the inner walker's clobbering.
  expectInt("{ { 1 + 1; 2 + 2 }; x * 2 }", "Add;Add;Mul;", 10);
  // `let` yields unit — its initializer is emitted for the dbg trace
  // then discarded; the block continues to the real tail expression.
  expectInt("{ let y := 10; x + 1 }", "Add;", 6);
  // An if whose arms are blocks folds the condition then lowers the
  // taken block — x=5 > 3 selects the then arm's x + 10.
  expectInt("if x > 3 then { x + 10 } else { x * 2 }", "Gt;Add;", 15);
  // The false-cond twin selects the else block's x * 2.
  expectInt("if x > 9 then { x + 10 } else { x * 2 }", "Gt;Mul;", 10);
  // `static e` folds at stage time — emit_expr already evaluates eagerly,
  // so the operand's value is the result and no extra opcode is minted.
  expectInt("static (1 + 2)", "Add;", 3);

  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricFragment) {
  // EmitExprFrag is EmitExpr's parametric twin: the same emit_expr
  // traversal runs, but fragbuild routes every op through emit_op_f,
  // which mints/binds/chains ops into ONE deferred fragment instead of
  // running each eagerly. The epilogue seals it with a single
  // Value→Return + build_fragment/validate/register and leaves xhead
  // for runFragment — nothing evaluates until the caller runs the graph.
  // (2+3)*(4+5) must produce 45 as one fragment: the Mul's inputs are
  // the two Add ops' output cells, proving real op→op data flow rather
  // than the per-op eager evaluation EmitExpr performs.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");

  auto root = parseSourceToR1(h.ctx.arena, h.ctx.core, "(2 + 3) * (4 + 5)");
  ASSERT_TRUE(root.has_value()) << root.error();
  bindIdents(*root);
  const auto irec =
      varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
  ASSERT_TRUE(irec.has_value());
  const auto iholder =
      h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(iholder.has_value());
  ASSERT_TRUE(h.ctx.core
                  .writeValue(*iholder, 0, std::nullopt,
                              CellValue{zigzag::vortex::CellReference{*root}})
                  .has_value());
  if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
    zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                           h.ctx.arena.makeCell("cell")));
  auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  const auto opV    = readVar("optrace");
  const auto *opStr = std::get_if<std::string>(&opV);
  ASSERT_NE(opStr, nullptr);
  EXPECT_EQ(*opStr, "Add;Add;Mul;");

  const CellRef head = readOptCellVar("xhead");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto out = meta.runFragment(head, {});
  EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
  ASSERT_TRUE(out.result.has_value());
  const auto *n = std::get_if<std::int64_t>(&*out.result);
  ASSERT_NE(n, nullptr) << "expected int result";
  EXPECT_EQ(*n, 45);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricCallIdents) {
  // The deferred path's hardest shape: a builtin call over resolver-bound
  // idents. The call arm stages THREE operand slots (f2/f3 fake-fill the
  // absent third arg), so emit_op_f must bind only Max's real arity while
  // track_f still inventories the dummy — and the ident arm pushes each
  // arg's resolver-bound grab cell, which the op reads as its input at
  // run time. max(x, y) with x=5, y=8 must yield 8 as one deferred graph.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");

  auto root = parseSourceToR1(h.ctx.arena, h.ctx.core, "max(x, y)");
  ASSERT_TRUE(root.has_value()) << root.error();
  bindIdents(*root);
  const auto irec =
      varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
  ASSERT_TRUE(irec.has_value());
  const auto iholder =
      h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(iholder.has_value());
  ASSERT_TRUE(h.ctx.core
                  .writeValue(*iholder, 0, std::nullopt,
                              CellValue{zigzag::vortex::CellReference{*root}})
                  .has_value());
  if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
    zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                           h.ctx.arena.makeCell("cell")));
  auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  const auto opV    = readVar("optrace");
  const auto *opStr = std::get_if<std::string>(&opV);
  ASSERT_NE(opStr, nullptr);
  EXPECT_EQ(*opStr, "Max;");

  const CellRef head = readOptCellVar("xhead");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto out = meta.runFragment(head, {});
  EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
  ASSERT_TRUE(out.result.has_value());
  const auto *n = std::get_if<std::int64_t>(&*out.result);
  ASSERT_NE(n, nullptr) << "expected int result";
  EXPECT_EQ(*n, 8);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricBoolResult) {
  // Deferred coverage of the Bool result_type arm: `bool_not(false)`
  // lowers to #BOOL_NOT through emit_op_f, and frtrt's match must stamp
  // "Bool" so the sealed fragment's result_slot carries a Bool (`true`).
  // (Comparisons like `(x + y) < 20` are goal checks yielding their right
  // operand or failing, covered in StdMetaExprEmitterParametricComparisons.)
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");

  auto root = parseSourceToR1(h.ctx.arena, h.ctx.core, "bool_not(false)");
  ASSERT_TRUE(root.has_value()) << root.error();
  bindIdents(*root);
  const auto irec =
      varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
  ASSERT_TRUE(irec.has_value());
  const auto iholder =
      h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(iholder.has_value());
  ASSERT_TRUE(h.ctx.core
                  .writeValue(*iholder, 0, std::nullopt,
                              CellValue{zigzag::vortex::CellReference{*root}})
                  .has_value());
  if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
    zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                           h.ctx.arena.makeCell("cell")));
  auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  const auto opV    = readVar("optrace");
  const auto *opStr = std::get_if<std::string>(&opV);
  ASSERT_NE(opStr, nullptr);
  EXPECT_EQ(*opStr, "#BOOL_NOT;");

  const CellRef head = readOptCellVar("xhead");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  EXPECT_EQ(meta.resultTypeOf(head), std::optional<std::string>{"Bool"});
  const auto out = meta.runFragment(head, {});
  EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
  ASSERT_TRUE(out.result.has_value());
  const auto *b = std::get_if<bool>(&*out.result);
  ASSERT_NE(b, nullptr) << "expected bool result";
  EXPECT_TRUE(*b);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricBlock) {
  // Deferred block expressions: emit_block_stmt walks the statement
  // chain recursively, emitting each child through emit_expr and
  // discarding every value but the tail's. In fragbuild mode each
  // statement's ops chain onto the one deferred graph — the discarded
  // x + 1 still mints its Add (it runs, its cell is just unreferenced),
  // and only the tail y * 2 result reaches xstack for the seal. With
  // x=5, y=8 the block must yield 16 as one fragment, trace Add;Mul;.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");

  auto root = parseSourceToR1(h.ctx.arena, h.ctx.core, "{ x + 1; y * 2 }");
  ASSERT_TRUE(root.has_value()) << root.error();
  bindIdents(*root);
  const auto irec =
      varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "in_node", false);
  ASSERT_TRUE(irec.has_value());
  const auto iholder =
      h.ctx.arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(iholder.has_value());
  ASSERT_TRUE(h.ctx.core
                  .writeValue(*iholder, 0, std::nullopt,
                              CellValue{zigzag::vortex::CellReference{*root}})
                  .has_value());
  if (!h.ctx.arena.linked(*iholder, reloc, DimVector::POS))
    zigzag::expectWritten(h.ctx.arena.link(*iholder, reloc, DimVector::POS,
                                           h.ctx.arena.makeCell("cell")));
  auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(outcome) << "exec error=" << static_cast<int>(outcome.error());
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  const auto opV    = readVar("optrace");
  const auto *opStr = std::get_if<std::string>(&opV);
  ASSERT_NE(opStr, nullptr);
  EXPECT_EQ(*opStr, "Add;Mul;");

  const CellRef head = readOptCellVar("xhead");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto out = meta.runFragment(head, {});
  EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
  ASSERT_TRUE(out.result.has_value());
  const auto *n = std::get_if<std::int64_t>(&*out.result);
  ASSERT_NE(n, nullptr) << "expected int result";
  EXPECT_EQ(*n, 16);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricIf) {
  // Deferred `if` is the one expression kind eager evaluation can't do:
  // the condition is an op-output cell with no concrete value at emit
  // time, so emit_if_f builds a real Branch CFG — cond on the current
  // chain, then/else on Nop-headed arms, both Value-copying their result
  // into one cell at the join. x=5: `x > 3` is
  // true so the then arm's x + 10 yields 15; `x > 9` is false so the
  // else arm's x * 2 yields 10. Both branches are emitted (optrace
  // Gt;Add;Mul;) but only the taken one runs at fragment time.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : (name == "y" ? 8 : 0);
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto check = [&](const char *src, const char *wantOps, std::int64_t want) {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    ASSERT_TRUE(root.has_value()) << src << ": " << root.error();
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    ASSERT_TRUE(irec.has_value());
    const auto iholder =
        arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
    ASSERT_TRUE(iholder.has_value());
    ASSERT_TRUE(h.ctx.core
                    .writeValue(*iholder, 0, std::nullopt,
                                CellValue{zigzag::vortex::CellReference{*root}})
                    .has_value());
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    ASSERT_TRUE(outcome) << src
                         << " exec error=" << static_cast<int>(outcome.error());

    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    ASSERT_NE(opStr, nullptr);
    EXPECT_EQ(*opStr, wantOps) << src;

    const CellRef head = readOptCellVar("xhead");
    ASSERT_NE(head, noCell) << src;
    ASSERT_NE(head, h.ctx.core.noneCell()) << src;
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    ASSERT_TRUE(binds) << binds.error();
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    const auto out = meta.runFragment(head, {});
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *n = std::get_if<std::int64_t>(&*out.result);
    ASSERT_NE(n, nullptr) << src << " expected int result, got variant " << out.result->index();
    EXPECT_EQ(*n, want) << src;
  };

  check("if x > 3 then { x + 10 } else { x * 2 }", "Gt;Add;Mul;", 15);
  check("if x > 9 then { x + 10 } else { x * 2 }", "Gt;Add;Mul;", 10);
  check("if x > 3 then 10 else 20", "Gt;", 10);
  check("if x > 9 then 10 else 20", "Gt;", 20);
  check("if x > 3 then x + 1 else 20", "Gt;Add;", 6);
  check("if x > 9 then 10 else x * 2", "Gt;Mul;", 10);
  // An `if` as a non-final block statement still emits its CFG inline;
  // its value is discarded and the block yields the last statement.
  check("{ x + 1; if x > 1 then 10 else 20; x * 2 }", "Add;Gt;Mul;", 10);
  // An op-less cond — a Bool literal or a bound ident — mints no
  // main-chain op, so the Branch itself becomes the fragment entry and
  // evaluateTruthiness reads the cond cell directly.
  check("if true then { x + 1 } else { x * 2 }", "Add;Mul;", 6);
  check("if false then { x + 1 } else { x * 2 }", "Add;Mul;", 10);
  check("if 0 then { x + 1 } else { x * 2 }", "Add;Mul;", 10);
  check("if 1 then { x + 1 } else { x * 2 }", "Add;Mul;", 6);
  check("if x then { x + 1 } else { x * 2 }", "Add;Mul;", 6);
  // `not` as the cond — a unary op, so the cond mints ops and takes the
  // normal Branch path; lowers to the dedicated Not opcode. The Int cases
  // are the discriminating ones: Not reads evaluateTruthiness, so
  // `not 0` is true → then, where the old Eq(false,·) desugar compared a
  // Bool cell against an Int cell and fell to else. `!` is a different
  // spelling — force-unwrap per the checker/compiler — so it lowers to
  // #OPT_UNWRAP_HARD, which returns a non-none operand unchanged: the
  // Bool `true` passes through and the then-arm runs.
  check("if not (x > 3) then { x + 1 } else { x * 2 }", "Gt;Not;Add;Mul;", 10);
  check("if not (x > 9) then { x + 1 } else { x * 2 }", "Gt;Not;Add;Mul;", 6);
  check("if !(x > 3) then { x + 1 } else { x * 2 }",
        "Gt;#OPT_UNWRAP_HARD;Add;Mul;", 6);
  check("if not 0 then { x + 1 } else { x * 2 }", "Not;Add;Mul;", 6);
  check("if not 1 then { x + 1 } else { x * 2 }", "Not;Add;Mul;", 10);

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricSafenav) {
  // Deferred safenav (`base?.field`) is value-producing — the some arm
  // #OPT_UNWRAPs then #FINDs the field, the none arm yields noneCell —
  // the same two-way shape as deferred `if`, so emit_if_join closes it.
  // `t` binds a term (x=42, y="hi", sub→name="deep", and no
  // "missing" member) and `n` binds noneCell, exactly the bindings
  // VariableArityBuiltins uses for the eager path. optrace records every
  // emitted op whether or not its arm runs at fragment time.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      if (name == "t") {
        xanadu::vagent::TermBuilder subBuilder{h.ctx.core, "Sub"};
        subBuilder.field("name", h.ctx.arena.makeCell("deep"));
        const auto sub = subBuilder.build();
        xanadu::vagent::TermBuilder termBuilder{h.ctx.core, "Term"};
        termBuilder.field("x", h.ctx.arena.makeScalarCell(std::int64_t{42}));
        termBuilder.field("y", h.ctx.arena.makeCell("hi"));
        termBuilder.field("sub",
                          zigzag::vortex::makeReferenceCell(
                              h.ctx.arena, zigzag::vortex::CellReference{sub}));
        const auto term = termBuilder.build();
        zigzag::expectWritten(h.ctx.arena.link(
            node, dims.grab, Posward,
            zigzag::vortex::makeReferenceCell(
                h.ctx.arena, zigzag::vortex::CellReference{term})));
      } else if (name == "n") {
        // none is a reference to the canonical none cell.
        zigzag::expectWritten(h.ctx.arena.link(
            node, dims.grab, Posward,
            zigzag::vortex::makeReferenceCell(
                h.ctx.arena,
                zigzag::vortex::CellReference{h.ctx.core.noneCell()})));
      } else {
        const std::int64_t v = name == "x" ? 5 : name == "y" ? 8 : 0;
        zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                               h.ctx.arena.makeScalarCell(v)));
      }
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto check = [&](const char *src, const char *wantOps,
                   const std::function<void(const CellValue &)> &verify) {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return;
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    if (!irec) {
      ADD_FAILURE() << src << ": no in_node record";
      return;
    }
    const auto iholder =
        arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return;
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return;
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return;
    }

    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    ASSERT_NE(opStr, nullptr);
    EXPECT_EQ(*opStr, wantOps) << src;

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return;
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return;
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    const auto out = meta.runFragment(head, {});
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    if (!out.result) {
      ADD_FAILURE() << src << ": no result";
      return;
    }
    verify(*out.result);
  };

  // Some path on a real term: `t?.x`/`t?.y` Find their members and
  // `t?.missing` reads absent — all through the
  // #OPT_IS_SOME→#OPT_UNWRAP→Find some arm. None path: `n?.x` folds
  // to noneCell through the op-less else arm's Value copy.
  check("t?.x", "#OPT_IS_SOME;#OPT_UNWRAP;Find;", [](const CellValue &v) {
    const auto *n = std::get_if<std::int64_t>(&v);
    ASSERT_NE(n, nullptr) << "expected int result";
    EXPECT_EQ(*n, 42);
  });
  check("t?.y", "#OPT_IS_SOME;#OPT_UNWRAP;Find;", [](const CellValue &v) {
    const auto *s = std::get_if<std::string>(&v);
    ASSERT_NE(s, nullptr) << "expected str result";
    EXPECT_EQ(*s, "hi");
  });
  check("t?.missing", "#OPT_IS_SOME;#OPT_UNWRAP;Find;", [](const CellValue &v) {
    EXPECT_TRUE(std::holds_alternative<zigzag::vortex::Absent>(v))
        << "expected absent result";
  });
  check("n?.x", "#OPT_IS_SOME;#OPT_UNWRAP;Find;", [&](const CellValue &v) {
    const auto *n = std::get_if<zigzag::vortex::CellReference>(&v);
    ASSERT_NE(n, nullptr) << "expected a noneCell reference";
    EXPECT_EQ(n->cell, h.ctx.core.noneCell());
  });
  // A scalar some base Finds nothing: `x?.f` unwraps 5 then Find(5,"f")
  // reads absent.
  check("x?.f", "#OPT_IS_SOME;#OPT_UNWRAP;Find;", [](const CellValue &v) {
    EXPECT_TRUE(std::holds_alternative<zigzag::vortex::Absent>(v))
        << "expected absent result";
  });

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricUnwrapSoft) {
  // Deferred soft unwrap (`base?`) is the goal-directed fail-edge:
  // emit_unwrap_soft_f emits the base + #OPT_IS_SOME on the current
  // chain and a lone #OPT_UNWRAP as the some arm, then
  // emit_unwrap_soft_join mints the asymmetric Branch CFG — the success
  // arm copies its value into the join's result cell like an `if` arm,
  // but the none arm runs into Fail and produces no value. With no
  // Choice on the stack the VM's Fail reports "no remaining choice
  // points" and runFragment surfaces VmFault — `none?`'s contract.
  // `x` binds 5 (some) and `n` binds noneCell; `none` is the canonical
  // none literal. optrace records both emitted ops whether or not the
  // runtime takes the arm.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t noneV =
          static_cast<std::int64_t>(h.ctx.core.noneCell());
      const std::int64_t v = name == "x" ? 5 : name == "n" ? noneV : 0;
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  // Runs EmitExprFrag on src and returns the runFragment outcome so each
  // case can assert either a produced value or the VmFault refusal.
  auto run = [&](const char *src, const char *wantOps) -> MetaRunOutcome {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return {};
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    const auto iholder =
        irec ? arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS)
             : std::nullopt;
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return {};
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return {};
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return {};
    }

    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    if (opStr == nullptr) {
      ADD_FAILURE() << src << ": optrace is not a string";
      return {};
    }
    EXPECT_EQ(*opStr, wantOps) << src;

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return {};
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return {};
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    return meta.runFragment(head, {});
  };

  // Some path: `x?` unwraps 5 and `5?` unwraps the literal — both reach
  // the UNWRAP arm, copy its out into the result cell, and Return it.
  for (const char *src : {"x?", "5?"}) {
    const auto out = run(src, "#OPT_IS_SOME;#OPT_UNWRAP;");
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *v = std::get_if<std::int64_t>(&*out.result);
    ASSERT_NE(v, nullptr) << src << " expected int result, got variant " << out.result->index();
    EXPECT_EQ(*v, 5) << src;
  }
  // None path: `n?` and the `none` literal both fold isSome to false, so
  // Branch takes the else edge — Jump→Fail with no choicepoint to catch
  // it. runFragment reports VmFault; that IS the goal-failure contract.
  for (const char *src : {"n?", "none?"}) {
    const auto out = run(src, "#OPT_IS_SOME;#OPT_UNWRAP;");
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::VmFault)
        << src << " " << out.detail;
    EXPECT_FALSE(out.result.has_value()) << src;
  }

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricAlternation) {
  // Deferred `a | b` is goal-directed alternation, not the logical Or the
  // binary arm maps it to. emit_alt_f emits each operand on its own
  // Nop-headed arm and emit_alt_join mints Choice{in0=rightEntry,
  // d.spin->leftEntry}; both arms copy into one result cell at a Nop
  // join. The fragment's ChoiceDepth head and closing Cut retire the
  // choicepoint, so a completed run leaks no CP/mark onto the shared VM.
  // The VM pushes (cursor,rightEntry) then spins into the left arm; with
  // no fail-edge in either arm the left always wins and the right stays
  // unreachable-but-valid. optrace records the arm expression ops in
  // emission order (left then right); the Choice/copy/Jump/Return CFG
  // ops are meta-minted, not traced. `x`=5, `y`=10 so a left/right swap
  // is visible in the result.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : name == "y" ? 10 : 0;
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto run = [&](const char *src, const char *wantOps,
                 std::int64_t want) -> MetaRunOutcome {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return {};
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    const auto iholder =
        irec ? arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS)
             : std::nullopt;
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return {};
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return {};
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return {};
    }

    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    if (opStr == nullptr) {
      ADD_FAILURE() << src << ": optrace is not a string";
      return {};
    }
    const auto dbgV    = readVar("dbg");
    const auto *dbgStr = std::get_if<std::string>(&dbgV);
    EXPECT_EQ(*opStr, wantOps)
        << src << " dbg=" << (dbgStr != nullptr ? *dbgStr : "?");

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return {};
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return {};
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    auto fragOut = meta.runFragment(head, {});
    EXPECT_EQ(fragOut.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << fragOut.detail;
    if (!fragOut.result.has_value()) {
      ADD_FAILURE() << src << ": no result";
      return fragOut;
    }
    const auto *v = std::get_if<std::int64_t>(&*fragOut.result);
    if (v == nullptr) {
      ADD_FAILURE() << src << ": result not int64";
      return fragOut;
    }
    EXPECT_EQ(*v, want) << src;
    return fragOut;
  };

  // Value-producing alternation: the left arm always wins (no fail-edge),
  // proving the Choice CFG builds, validates, and returns the left value.
  // Literal arms mint no ops so their copy is the arm entry; op arms tail
  // their last op into the copy.
  run("x | 7", "", 5);
  run("5 | 7", "", 5);
  run("7 | x", "", 7);
  run("x | y", "", 5);
  run("x + 1 | y * 2", "Add;Mul;", 6);
  run("2 * 3 | x", "Mul;", 6);
  run("x + 1 | 99", "Add;", 6);

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricNested) {
  // Deferred constructs at any depth: each one splices into the chain it
  // is emitted on and leaves a join as the new tail, with its pending
  // cells on the xctx frame stack, so constructs nest inside operands and
  // inside each other's arms. A `|` choicepoint stays open past its join,
  // so a failure later in the expression resumes its right arm. `x`=5,
  // `y`=10, `n` binds the none cell.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const auto noneV     = static_cast<std::int64_t>(h.ctx.core.noneCell());
      const std::int64_t v = name == "x"   ? 5
                             : name == "y" ? 10
                             : name == "n" ? noneV
                                           : 0;
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto run = [&](const char *src, const char *wantOps,
                 std::int64_t want) -> MetaRunOutcome {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return {};
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    const auto iholder =
        irec ? arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS)
             : std::nullopt;
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return {};
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return {};
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return {};
    }

    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    if (opStr == nullptr) {
      ADD_FAILURE() << src << ": optrace is not a string";
      return {};
    }
    const auto dbgV    = readVar("dbg");
    const auto *dbgStr = std::get_if<std::string>(&dbgV);
    EXPECT_EQ(*opStr, wantOps)
        << src << " dbg=" << (dbgStr != nullptr ? *dbgStr : "?");

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return {};
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return {};
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    auto fragOut = meta.runFragment(head, {});
    EXPECT_EQ(fragOut.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << fragOut.detail;
    if (!fragOut.result.has_value()) {
      ADD_FAILURE() << src << ": no result";
      return fragOut;
    }
    const auto *v = std::get_if<std::int64_t>(&*fragOut.result);
    if (v == nullptr) {
      ADD_FAILURE() << src << ": result not int64";
      return fragOut;
    }
    EXPECT_EQ(*v, want) << src;
    return fragOut;
  };

  // Constructs as operands.
  run("(x | 7) + 1", "Add;", 6);
  run("(if x > 3 then 10 else 20) * 2", "Gt;Mul;", 20);
  run("(x & y) + 1", "Add;", 11);
  // Constructs inside arms.
  run("if x > 3 then (if y > 20 then 1 else 2) else 3", "Gt;Gt;", 2);
  run("if x > 3 then n? | 4 else 0", "Gt;#OPT_IS_SOME;#OPT_UNWRAP;", 4);
  run("n? | x", "#OPT_IS_SOME;#OPT_UNWRAP;", 5);
  run("x | y | 3", "", 5);
  run("n? | n? | 9", "#OPT_IS_SOME;#OPT_UNWRAP;#OPT_IS_SOME;#OPT_UNWRAP;", 9);
  // A failure inside an arm backtracks to the enclosing alternative.
  run("(n? | 7) + 1", "#OPT_IS_SOME;#OPT_UNWRAP;Add;", 8);
  run("(n? & 3) | 4", "#OPT_IS_SOME;#OPT_UNWRAP;", 4);
  // A failure AFTER the join resumes the still-open choicepoint: the
  // left arm yields none, `?` fails on it, and the right arm's 5 is
  // unwrapped instead.
  run("(n | x)?", "#OPT_IS_SOME;#OPT_UNWRAP;", 5);

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricAlternationBacktrack) {
  // The left-wins cases above never take Choice's backtrack edge. Here
  // the left arm's StrToInt fails at runtime on non-numeric text; the VM
  // backtracks to Choice.in0, so the right arm's value is the result —
  // proof that rightEntry is wired and that the fragment's closing Cut
  // still leaves no choicepoint behind when the right arm produced it.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : name == "y" ? 10 : 0;
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto run = [&](const char *src, const char *wantOps,
                 std::int64_t want) -> MetaRunOutcome {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return {};
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    const auto iholder =
        irec ? arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS)
             : std::nullopt;
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return {};
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return {};
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return {};
    }

    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    if (opStr == nullptr) {
      ADD_FAILURE() << src << ": optrace is not a string";
      return {};
    }
    const auto dbgV    = readVar("dbg");
    const auto *dbgStr = std::get_if<std::string>(&dbgV);
    EXPECT_EQ(*opStr, wantOps)
        << src << " dbg=" << (dbgStr != nullptr ? *dbgStr : "?");

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return {};
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return {};
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    auto fragOut = meta.runFragment(head, {});
    EXPECT_EQ(fragOut.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << fragOut.detail;
    if (!fragOut.result.has_value()) {
      ADD_FAILURE() << src << ": no result";
      return fragOut;
    }
    const auto *v = std::get_if<std::int64_t>(&*fragOut.result);
    if (v == nullptr) {
      ADD_FAILURE() << src << ": result not int64";
      return fragOut;
    }
    EXPECT_EQ(*v, want) << src;
    return fragOut;
  };

  run("str_to_int(\"abc\") | 7", "StrToInt;", 7);
  run("str_to_int(\"abc\") | x * 2", "StrToInt;Mul;", 10);
  run("str_to_int(\"12\") | 7", "StrToInt;", 12);

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricConjunction) {
  // Deferred `a & b` is goal-directed conjunction, not the logical And
  // the binary arm maps it to. Unlike `|` it mints no CFG: emit_and_f
  // emits both operands on the current chain and drops left's result,
  // so right's cell is the fragment result. optrace therefore lists
  // left's ops before right's. `x`=5, `y`=10 so taking
  // the wrong side is visible in the result.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x" ? 5 : name == "y" ? 10 : 0;
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto run = [&](const char *src, const char *wantOps,
                 std::int64_t want) -> MetaRunOutcome {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return {};
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    const auto iholder =
        irec ? arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS)
             : std::nullopt;
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return {};
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return {};
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return {};
    }

    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    if (opStr == nullptr) {
      ADD_FAILURE() << src << ": optrace is not a string";
      return {};
    }
    const auto dbgV    = readVar("dbg");
    const auto *dbgStr = std::get_if<std::string>(&dbgV);
    EXPECT_EQ(*opStr, wantOps)
        << src << " dbg=" << (dbgStr != nullptr ? *dbgStr : "?");

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return {};
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return {};
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    auto fragOut = meta.runFragment(head, {});
    EXPECT_EQ(fragOut.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << fragOut.detail;
    if (!fragOut.result.has_value()) {
      ADD_FAILURE() << src << ": no result";
      return fragOut;
    }
    const auto *v = std::get_if<std::int64_t>(&*fragOut.result);
    if (v == nullptr) {
      ADD_FAILURE() << src << ": result not int64";
      return fragOut;
    }
    EXPECT_EQ(*v, want) << src;
    return fragOut;
  };

  // Root `a & b` is sequencing, not logical And: both operands run in
  // order on one chain (optrace shows left's ops before right's) and the
  // fragment yields the RIGHT value — `x + 1 & y` is 10, where `|` would
  // give 6 and And would give a Bool. No choicepoint is pushed.
  run("x + 1 & y", "Add;", 10);
  run("x & y * 2", "Mul;", 20);
  run("x + 1 & y * 2", "Add;Mul;", 20);
  run("(x + 1) & (y - 3)", "Add;Sub;", 7);
  run("7 & x + 1", "Add;", 6);

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricComparisons) {
  // Deferred comparisons are goal checks matching compiler.cpp: truthy
  // comparisons yield their right operand (including 0 or Str); falsy
  // comparisons hit Fail (VmFault / produced=false when uncaught).
  // `x`=5, `y`=8, `z`=0.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x"   ? 5
                             : name == "y" ? 8
                             : name == "z" ? 0
                                           : 0;
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto runExpr = [&](const char *src, const char *wantOps) -> MetaRunOutcome {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return {};
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    const auto iholder =
        irec ? arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS)
             : std::nullopt;
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return {};
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return {};
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return {};
    }
    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    if (opStr == nullptr) {
      ADD_FAILURE() << src << ": optrace is not a string";
      return {};
    }
    EXPECT_EQ(*opStr, wantOps) << src;

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return {};
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return {};
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    return meta.runFragment(head, {});
  };

  auto expectInt = [&](const char *src, const char *ops, std::int64_t want) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    EXPECT_TRUE(out.produced) << src;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *v = std::get_if<std::int64_t>(&*out.result);
    ASSERT_NE(v, nullptr) << src << " expected int64";
    EXPECT_EQ(*v, want) << src;
  };
  auto expectStr = [&](const char *src, const char *ops,
                       const std::string &want) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    EXPECT_TRUE(out.produced) << src;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *s = std::get_if<std::string>(&*out.result);
    ASSERT_NE(s, nullptr) << src << " expected string";
    EXPECT_EQ(*s, want) << src;
  };
  auto expectFail = [&](const char *src, const char *ops) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::VmFault) << src;
    EXPECT_FALSE(out.produced) << src;
    EXPECT_FALSE(out.result.has_value()) << src;
  };

  // Succeeding comparisons yield their right operand.
  expectInt("x == 5", "Eq;", 5);
  expectInt("z == 0", "Eq;", 0);
  expectInt("x != 6", "Neq;", 6);
  expectInt("(x + y) < 20", "Add;Lt;", 20);
  expectInt("x <= 5", "Lte;", 5);
  expectInt("y > x", "Gt;", 5);
  expectInt("x >= 5", "Gte;", 5);
  expectStr("\"ab\" == \"ab\"", "Eq;", "ab");
  expectStr("\"ab\" != \"cd\"", "Neq;", "cd");

  // Failing comparisons hit Fail.
  expectFail("x == 6", "Eq;");
  expectFail("x != 5", "Neq;");
  expectFail("y < x", "Lt;");
  expectFail("y <= x", "Lte;");
  expectFail("x > y", "Gt;");
  expectFail("x >= y", "Gte;");
  expectFail("\"ab\" == \"cd\"", "Eq;");

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricNotCmp) {
  // Deferred `not (e)` implements negation-as-failure matching compiler.cpp:
  // when `e` fails/backtracks (or evaluates falsy), `not (e)` succeeds with
  // Unit; when `e` succeeds (and is truthy or self-gated), `not (e)` cuts its
  // own choicepoint and fails, backtracking to any enclosing `|` or `if`.
  // `x`=5, `y`=8, `z`=0, `n`=noneCell.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const auto noneV     = static_cast<std::int64_t>(h.ctx.core.noneCell());
      const std::int64_t v = name == "x"   ? 5
                             : name == "y" ? 8
                             : name == "z" ? 0
                             : name == "n" ? noneV
                                           : 0;
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto runExpr = [&](const char *src, const char *wantOps) -> MetaRunOutcome {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return {};
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    const auto iholder =
        irec ? arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS)
             : std::nullopt;
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return {};
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return {};
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return {};
    }
    const auto opV    = readVar("optrace");
    const auto *opStr = std::get_if<std::string>(&opV);
    if (opStr == nullptr) {
      ADD_FAILURE() << src << ": optrace is not a string";
      return {};
    }
    EXPECT_EQ(*opStr, wantOps) << src;

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return {};
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return {};
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    return meta.runFragment(head, {});
  };

  auto expectUnit = [&](const char *src, const char *ops) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    EXPECT_TRUE(out.produced) << src;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *s = std::get_if<std::string>(&*out.result);
    ASSERT_NE(s, nullptr) << src << " expected Unit";
    EXPECT_TRUE(s->empty()) << src;
  };
  auto expectInt = [&](const char *src, const char *ops, std::int64_t want) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    EXPECT_TRUE(out.produced) << src;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *v = std::get_if<std::int64_t>(&*out.result);
    ASSERT_NE(v, nullptr) << src << " expected int64";
    EXPECT_EQ(*v, want) << src;
  };
  auto expectFail = [&](const char *src, const char *ops) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::VmFault) << src;
    EXPECT_FALSE(out.produced) << src;
    EXPECT_FALSE(out.result.has_value()) << src;
  };

  // Standalone `not (<cmp>)`: succeeds (Unit) when cmp is false, fails when
  // true.
  expectFail("not (x == 5)", "Eq;Not;");
  expectUnit("not (x == 6)", "Eq;Not;");
  expectUnit("not (x != 5)", "Neq;Not;");
  expectFail("not (x != 6)", "Neq;Not;");
  expectUnit("not (x < 5)", "Lt;Not;");
  expectFail("not (x <= 5)", "Lte;Not;");
  expectUnit("not (x > 5)", "Gt;Not;");
  expectFail("not (x >= 5)", "Gte;Not;");
  expectFail("not (z == 0)", "Eq;Not;");
  expectUnit("not (x == 0)", "Eq;Not;");

  // `not (<cmp>)` in `&` and `|` chains (backtracking on failure).
  expectFail("not (x == 5) & 10", "Eq;Not;");
  expectInt("not (x == 6) & 10", "Eq;Not;", 10);
  expectInt("(not (x == 5) & 10) | 20", "Eq;Not;", 20);
  expectInt("(not (x == 6) & 10) | 20", "Eq;Not;", 10);

  // `not` over compound / self-gated operands (even when `&` yields 0).
  expectUnit("not ((x > 3) & (y > 20))", "Gt;Gt;");
  expectFail("not ((x > 3) & (z == 0))", "Gt;Eq;");
  expectUnit("not (not (x > 3))", "Gt;Not;");
  expectFail("not (not (x > 9))", "Gt;Not;");
  expectUnit("not (n?)", "#OPT_IS_SOME;#OPT_UNWRAP;");
  expectFail("not (x?)", "#OPT_IS_SOME;#OPT_UNWRAP;");

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricNestedComparisons) {
  // Nested combinations of `if`, `|`, `&`, `not`, and comparisons:
  // comparisons yielding falsy values (`z == 0`) still take the `then` arm
  // inside `if` and compound `&`/`|` conditions because `cgself` tracks
  // self-gating across chains. `x`=5, `y`=10, `z`=0.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::int64_t v = name == "x"   ? 5
                             : name == "y" ? 10
                             : name == "z" ? 0
                                           : 0;
      zigzag::expectWritten(h.ctx.arena.link(node, dims.grab, Posward,
                                             h.ctx.arena.makeScalarCell(v)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };

  auto expectInt = [&](const char *src, std::int64_t want) {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    ASSERT_TRUE(root.has_value()) << src << ": " << root.error();
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    ASSERT_TRUE(irec.has_value());
    const auto iholder =
        arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS);
    ASSERT_TRUE(iholder.has_value());
    ASSERT_TRUE(h.ctx.core
                    .writeValue(*iholder, 0, std::nullopt,
                                CellValue{zigzag::vortex::CellReference{*root}})
                    .has_value());
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    ASSERT_TRUE(outcome) << src
                         << " exec error=" << static_cast<int>(outcome.error());

    const CellRef head = readOptCellVar("xhead");
    ASSERT_NE(head, noCell) << src;
    ASSERT_NE(head, h.ctx.core.noneCell()) << src;
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    ASSERT_TRUE(binds) << binds.error();
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    const auto out = meta.runFragment(head, {});
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    EXPECT_TRUE(out.produced) << src;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *v = std::get_if<std::int64_t>(&*out.result);
    ASSERT_NE(v, nullptr) << src << " expected int64";
    EXPECT_EQ(*v, want) << src;
  };

  // Comparisons returning 0 still satisfy `if` conditions directly and under
  // `&`/`|`.
  expectInt("if z == 0 then 10 else 20", 10);
  expectInt("if x == 0 then 10 else 20", 20);
  expectInt("if (x > 3) & (z == 0) then 10 else 20", 10);
  expectInt("if (x > 3) & (z == 1) then 10 else 20", 20);
  expectInt("if (x > 9) | (z == 0) then 10 else 20", 10);
  expectInt("if (x > 9) | (z == 1) then 10 else 20", 20);

  // Goal-directed `&`, `|`, and nested `if` combinations.
  expectInt("((x == 5) & 10) | 20", 10);
  expectInt("((x == 9) & 10) | 20", 20);
  expectInt("(x == 9) | (x == 5)", 5);
  expectInt("(x < 3 & 10) | (x < 10 & 20) | 30", 20);
  expectInt("if (x > 3 & y < 20) then (if z == 0 | x == 9 then 100 else 200) "
            "else 300",
            100);
  expectInt(
      "if (x > 9 | y > 20) then 100 else (if not (x == 5) then 200 else 300)",
      300);
  expectInt("if (if x > 3 then y == 10 else z == 0) then 42 else 99", 42);
  expectInt("if (if x > 9 then y == 10 else z == 1) then 42 else 99", 99);

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterParametricScan) {
  // Deferred `s ? body` (Binary "?") and the nine scan builtins
  // (tab/move/upto/any/many/match/find/pos/subject) in EmitExprFrag.
  ExecutorHarness h;
  VagentExecutor exec;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/expr_emitter.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image = h.lower(buffer.str());
  ASSERT_TRUE(image);

  const auto &dims                        = h.ctx.core.dims();
  std::function<void(CellRef)> bindIdents = [&](CellRef node) {
    if (node == noCell || !h.ctx.arena.contains(node)) return;
    if (h.ctx.arena.textOf(node) == "ident") {
      const auto nameCell = h.ctx.arena.linked(node, dims.name, Posward);
      const auto name =
          nameCell ? h.ctx.arena.textOf(*nameCell) : std::string{};
      const std::string sv = name == "sh"   ? "hello world"
                             : name == "st" ? "left\tright"
                             : name == "sn" ? "plain"
                             : name == "sk" ? "key:value"
                             : name == "sa" ? "a123"
                             : name == "se" ? ""
                             : name == "sx" ? "xyz"
                                            : "";
      zigzag::expectWritten(
          h.ctx.arena.link(node, dims.grab, Posward, h.ctx.arena.makeCell(sv)));
    }
    CellRef child = noCell;
    if (const auto c = h.ctx.arena.linked(node, dims.grab, Posward)) child = *c;
    while (child != noCell && h.ctx.arena.contains(child)) {
      bindIdents(child);
      child = h.ctx.arena.linked(child, dims.step, Posward).value_or(noCell);
    }
  };

  auto first = exec(h.execution("EmitExprFrag"), h.ctx);
  ASSERT_TRUE(first) << "init exec error=" << static_cast<int>(first.error());
  const auto reloc = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  auto &arena      = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readVar = [&](const char *name) -> CellValue {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return CellValue{std::string{}};
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return CellValue{std::string{}};
    const auto r = h.ctx.core.render(*val);
    return r ? *r : CellValue{std::string{}};
  };

  auto runExpr = [&](const char *src, const char *wantOps) -> MetaRunOutcome {
    auto root = parseSourceToR1(arena, h.ctx.core, src);
    if (!root) {
      ADD_FAILURE() << src << ": " << root.error();
      return {};
    }
    bindIdents(*root);
    const auto irec =
        varsRecord(arena, h.ctx.core, image->agentCell, "in_node", false);
    const auto iholder =
        irec ? arena.linked(*irec, h.ctx.core.dims().values, DimVector::POS)
             : std::nullopt;
    if (!iholder) {
      ADD_FAILURE() << src << ": no in_node holder";
      return {};
    }
    if (!h.ctx.core
             .writeValue(*iholder, 0, std::nullopt,
                         CellValue{zigzag::vortex::CellReference{*root}})
             .has_value()) {
      ADD_FAILURE() << src << ": in_node write failed";
      return {};
    }
    if (!arena.linked(*iholder, reloc, DimVector::POS))
      zigzag::expectWritten(
          arena.link(*iholder, reloc, DimVector::POS, arena.makeCell("cell")));
    auto outcome = exec(h.execution("EmitExprFrag"), h.ctx);
    if (!outcome) {
      ADD_FAILURE() << src
                    << " exec error=" << static_cast<int>(outcome.error());
      return {};
    }
    if (wantOps != nullptr) {
      const auto opV    = readVar("optrace");
      const auto *opStr = std::get_if<std::string>(&opV);
      if (opStr == nullptr) {
        ADD_FAILURE() << src << ": optrace is not a string";
        return {};
      }
      EXPECT_EQ(*opStr, wantOps) << src;
    }

    const CellRef head = readOptCellVar("xhead");
    if (head == noCell || head == h.ctx.core.noneCell()) {
      ADD_FAILURE() << src << ": no fragment head";
      return {};
    }
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    if (!binds) {
      ADD_FAILURE() << src << ": binds failed";
      return {};
    }
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    const auto out = meta.runFragment(head, {});
    EXPECT_FALSE(
        arena.linked(h.ctx.core.home(), h.ctx.core.findOrMintDimension("d.scan"), DimVector::POS).has_value())
        << src << " leaked cursor on d.scan";
    return out;
  };

  auto expectInt = [&](const char *src, const char *ops, std::int64_t want) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    EXPECT_TRUE(out.produced) << src;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *v = std::get_if<std::int64_t>(&*out.result);
    ASSERT_NE(v, nullptr) << src << " expected int64";
    EXPECT_EQ(*v, want) << src;
  };
  auto expectStr = [&](const char *src, const char *ops,
                       std::string_view want) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None)
        << src << " " << out.detail;
    EXPECT_TRUE(out.produced) << src;
    ASSERT_TRUE(out.result.has_value()) << src;
    const auto *v = std::get_if<std::string>(&*out.result);
    ASSERT_NE(v, nullptr) << src << " expected string";
    EXPECT_EQ(*v, want) << src;
  };
  auto expectFail = [&](const char *src, const char *ops) {
    const auto out = runExpr(src, ops);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::VmFault) << src;
    EXPECT_FALSE(out.produced) << src;
    EXPECT_FALSE(out.result.has_value()) << src;
  };

  // Basic match, move, tab (success and failure/backtracking).
  expectInt("sh ? match(\"hello\")", "ScanMatch;", 6);
  expectFail("sh ? match(\"world\")", "ScanMatch;");
  expectStr("sh ? move(5)", "ScanMove;", "hello");
  expectFail("sh ? move(99)", "ScanMove;");
  expectStr("sh ? tab(6)", "ScanTab;", "hello");
  expectFail("sh ? tab(99)", "ScanTab;");

  // Front-end idiom: s ? (tab(upto("\t")) | "").
  expectStr("st ? (tab(upto(\"\\t\")) | \"\")", "ScanUpto;ScanTab;", "left");
  expectStr("sn ? (tab(upto(\"\\t\")) | \"\")", "ScanUpto;ScanTab;", "");

  // any + many (both direct position combination and extracted string concat).
  expectStr("sa ? (tab(any(\"abc\")) ++ tab(many(\"0123456789\")))",
            "ScanAny;ScanTab;ScanMany;ScanTab;Add;", "a123");
  expectFail("sn ? (tab(any(\"abc\")) ++ tab(many(\"0123456789\")))", nullptr);
  expectInt("sa ? (any(\"abc\") & many(\"a123\"))", "ScanAny;ScanMany;", 5);

  // find, pos (0-arg and 1-arg), and subject.
  expectInt("sk ? find(\":\")", "ScanFind;", 4);
  expectFail("sn ? find(\":\")", "ScanFind;");
  expectInt("sk ? (move(2) & pos())", "ScanMove;ScanPos;", 3);
  expectInt("sk ? (move(2) & pos(3))", "ScanMove;ScanPos;", 3);
  expectFail("sk ? (move(2) & pos(1))", "ScanMove;ScanPos;");
  expectStr("sk ? subject()", "ScanSubject;", "key:value");
  expectStr("se ? subject()", "ScanSubject;", "");

  // Chained and nested scans.
  expectStr("sk ? (tab(upto(\":\")) & move(1) & tab(0))",
            "ScanUpto;ScanTab;ScanMove;ScanTab;", "value");
  expectStr("sk ? (tab(upto(\":\")) & (sx ? match(\"xy\")) & move(1) & tab(0))",
            nullptr, "value");
  expectFail(
      "sk ? (tab(upto(\":\")) & (sn ? match(\"xy\")) & move(1) & tab(0))",
      nullptr);

  // Scan inside `if` and `|` (including empty-string success self-gating).
  expectInt("if (sh ? match(\"hello\")) then 10 else 20", "ScanMatch;", 10);
  expectInt("if (sn ? match(\"hello\")) then 10 else 20", "ScanMatch;", 20);
  expectInt("if (sn ? (tab(upto(\"\\t\")) | \"\")) then 10 else 20", nullptr,
            10);
  expectInt("if (se ? subject()) then 10 else 20", "ScanSubject;", 10);
  expectInt("(sn ? match(\"hello\")) | 99", "ScanMatch;", 99);
  expectInt("(sh ? match(\"hello\")) | 99", "ScanMatch;", 6);

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaExprEmitterTypeDirectedIndexAndBoolGate) {
  WorkerContext ctx;
  auto &arena      = ctx.arena;
  auto &core       = ctx.core;
  auto &vm         = ctx.vm;
  const auto &dims = core.dims();

  const CellRef progRoot  = core.home();
  const CellRef agentCell = arena.makeCell();
  auto binds              = mintMetaBindSet(arena, core, progRoot, agentCell);
  ASSERT_TRUE(binds.has_value()) << binds.error();
  MetaRuntime meta(core, vm, *binds);

  const auto makeParam = [&](std::string_view name, std::string_view type) {
    const CellRef p = arena.makeCell(std::string(name));
    zigzag::expectWritten(
        arena.link(p, dims.values, Posward, arena.makeCell(std::string(type))));
    return p;
  };
  const auto hasNamedOp = [&](CellRef head, std::string_view label) {
    for (const CellRef m :
         stepChain(arena, head, binds->dims.recipe, dims.step)) {
      // A member naming a cell is a reference cell.
      const auto target = arena.handleTarget(m);
      if (!target || !arena.contains(*target)) continue;
      if (arena.textOf(*target) == label) return true;
    }
    return false;
  };
  const auto hasOpcode = [&](CellRef head, OpcodeKind kind) {
    for (const CellRef m :
         stepChain(arena, head, binds->dims.recipe, dims.step)) {
      const auto target = arena.handleTarget(m);
      if (!target || !arena.contains(*target)) continue;
      if (const auto k = arena.asInt64(*target);
          k && *k == static_cast<std::int64_t>(kind)) {
        return true;
      }
    }
    return false;
  };
  const auto descResultType = [&](CellRef head) -> std::string {
    const auto desc = arena.linked(head, dims.values, Posward);
    if (!desc) return {};
    const auto rec =
        xanadu::vagent::test::descriptorRecord(core, *desc, "result");
    if (!rec) return {};
    const auto rtCell = arena.linked(*rec, dims.name, Posward);
    return rtCell ? std::string(arena.textOf(*rtCell)) : std::string{};
  };
  const auto descInt = [&](CellRef head, std::string_view key) -> std::int64_t {
    const auto desc = arena.linked(head, dims.values, Posward);
    if (!desc) return -1;
    const auto rec = xanadu::vagent::test::descriptorRecord(core, *desc, key);
    if (!rec) return -1;
    const auto val = arena.linked(*rec, dims.values, Posward);
    if (!val) return -1;
    // pure and closed are flags; arity is a count.
    if (const auto flag = arena.asBool(*val)) return *flag ? 1 : 0;
    return arena.asInt64(*val).value_or(-1);
  };

  // 1. Type-directed `index`: Str -> StrSlice, List<Int> -> #RANK_AT /
  // #RANK_SLICE, Map<Str, Int> -> #MAP_GET, plus descriptor metadata.
  {
    const CellRef pS = makeParam("s", "Str");
    auto r1          = parseSourceToR1(arena, core, "s[2]");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, pS, true);
    ASSERT_TRUE(chk.ok) << chk.error;

    auto em = runInlangEmitter(arena, core, vm, meta, "td:str_idx", *r1, pS);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_TRUE(hasOpcode(*em.head, OpcodeKind::StrSlice));
    EXPECT_EQ(descResultType(*em.head), "Str");
    EXPECT_EQ(descInt(*em.head, "pure"), 1);
    EXPECT_EQ(descInt(*em.head, "closed"), 1);

    auto out = meta.runFragment(*em.head, {std::string("hello")});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    EXPECT_EQ(std::get<std::string>(*out.result), "e");
  }
  {
    const CellRef pS = makeParam("s", "Str");
    auto r1          = parseSourceToR1(arena, core, "s[2..4]");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, pS, true);
    ASSERT_TRUE(chk.ok) << chk.error;

    auto em = runInlangEmitter(arena, core, vm, meta, "td:str_slice", *r1, pS);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_TRUE(hasOpcode(*em.head, OpcodeKind::StrSlice));
    EXPECT_EQ(descResultType(*em.head), "Str");

    auto out = meta.runFragment(*em.head, {std::string("hello")});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    EXPECT_EQ(std::get<std::string>(*out.result), "ell");
  }
  {
    auto r1 = parseSourceToR1(arena, core, "{ let xs := [10, 20, 30]; xs[2] }");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, std::nullopt, true);
    ASSERT_TRUE(chk.ok) << chk.error;

    auto em = runInlangEmitter(arena, core, vm, meta, "td:list_idx", *r1);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_TRUE(hasNamedOp(*em.head, "#RANK_AT"));
    EXPECT_EQ(descResultType(*em.head), "Int");

    auto out = meta.runFragment(*em.head, {});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    EXPECT_EQ(std::get<std::int64_t>(*out.result), 20);
  }
  {
    auto r1 =
        parseSourceToR1(arena, core, "{ let xs := [10, 20, 30]; xs[2..3] }");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, std::nullopt, true);
    ASSERT_TRUE(chk.ok) << chk.error;

    auto em = runInlangEmitter(arena, core, vm, meta, "td:list_slice", *r1);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_TRUE(hasNamedOp(*em.head, "#RANK_SLICE"));
    EXPECT_EQ(descResultType(*em.head), "List<Int>");

    auto out = meta.runFragment(*em.head, {});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    // A List value is a reference to its rank head.
    const auto *const listRef =
        std::get_if<zigzag::vortex::CellReference>(&*out.result);
    ASSERT_NE(listRef, nullptr) << "got variant " << out.result->index();
    const auto listHead = listRef->cell;
    const auto elems = zigzag::rank(arena, listHead, dims.step) |
                       std::ranges::to<std::vector>();
    ASSERT_EQ(elems.size(), 2u);
    EXPECT_EQ(arena.asInt64(elems[0]), 20);
    EXPECT_EQ(arena.asInt64(elems[1]), 30);
  }
  {
    auto r1 = parseSourceToR1(arena, core,
                              "{ let m := Map { \"k\": 7 }; m[\"k\"] ?? 0 }");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, std::nullopt, true);
    ASSERT_TRUE(chk.ok) << chk.error;

    auto em = runInlangEmitter(arena, core, vm, meta, "td:map_idx", *r1);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_TRUE(hasNamedOp(*em.head, "#MAP_GET"));
    EXPECT_EQ(descResultType(*em.head), "Int");

    auto out = meta.runFragment(*em.head, {});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    EXPECT_EQ(std::get<std::int64_t>(*out.result), 7);
  }

  // 2. `boolGate` on `&` and `|` when operands have `+d.values == "Bool"`.
  {
    const CellRef pB = makeParam("b", "Bool");
    auto r1And       = parseSourceToR1(arena, core, "b & 42");
    ASSERT_TRUE(r1And.has_value()) << r1And.error();
    auto chkAnd = runInlangChecker(arena, core, vm, meta, *r1And, pB, true);
    ASSERT_TRUE(chkAnd.ok) << chkAnd.error;

    auto emAnd = runInlangEmitter(arena, core, vm, meta, "bg:and", *r1And, pB);
    ASSERT_TRUE(emAnd.ok) << emAnd.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_EQ(descResultType(*emAnd.head), "Int");
    EXPECT_EQ(descInt(*emAnd.head, "pure"), 0);

    auto okTrue = meta.runFragment(*emAnd.head, {true});
    EXPECT_TRUE(okTrue.produced);
    ASSERT_TRUE(okTrue.result.has_value());
    EXPECT_EQ(std::get<std::int64_t>(*okTrue.result), 42);

    auto failFalse = meta.runFragment(*emAnd.head, {false});
    EXPECT_FALSE(failFalse.produced);

    const CellRef pB1 = makeParam("b1", "Bool");
    const CellRef pB2 = makeParam("b2", "Bool");
    zigzag::expectWritten(arena.link(pB1, dims.step, Posward, pB2));
    auto r1Alt = parseSourceToR1(arena, core, "b1 | b2");
    ASSERT_TRUE(r1Alt.has_value()) << r1Alt.error();
    auto chkAlt = runInlangChecker(arena, core, vm, meta, *r1Alt, pB1, true);
    ASSERT_TRUE(chkAlt.ok) << chkAlt.error;

    auto emAlt = runInlangEmitter(arena, core, vm, meta, "bg:alt", *r1Alt, pB1);
    ASSERT_TRUE(emAlt.ok) << emAlt.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_EQ(descResultType(*emAlt.head), "Bool");
    EXPECT_EQ(descInt(*emAlt.head, "pure"), 0);

    auto altTrue = meta.runFragment(*emAlt.head, {true, false});
    EXPECT_TRUE(altTrue.produced);
    ASSERT_TRUE(altTrue.result.has_value());
    EXPECT_EQ(std::get<bool>(*altTrue.result), true);

    auto altFallback = meta.runFragment(*emAlt.head, {false, true});
    EXPECT_TRUE(altFallback.produced);
    ASSERT_TRUE(altFallback.result.has_value());
    EXPECT_EQ(std::get<bool>(*altFallback.result), true);

    auto altBothFalse = meta.runFragment(*emAlt.head, {false, false});
    EXPECT_FALSE(altBothFalse.produced);
  }

  // 3. Open capture sets `closed == 0` on the emitted descriptor.
  {
    const CellRef pX = makeParam("x", "Int");
    auto r1          = parseSourceToR1(arena, core, "x + captured_ext");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, pX, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    EXPECT_FALSE(chk.closed);

    auto em = runInlangEmitter(arena, core, vm, meta, "meta:open_cap", *r1, pX);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_EQ(descInt(*em.head, "closed"), 0);
  }
}

TEST(VagentExecutorTest, StdMetaExprEmitterStage5AggregatesControlAndMeta) {
  WorkerContext ctx;
  auto &arena      = ctx.arena;
  auto &core       = ctx.core;
  auto &vm         = ctx.vm;
  const auto &dims = core.dims();
  const auto intOf = [](const auto &v) -> std::int64_t {
    if (const auto *p = std::get_if<std::int64_t>(&v)) return *p;
    ADD_FAILURE() << "expected Int, got variant " << v.index();
    return -999;
  };

  const CellRef progRoot  = core.home();
  const CellRef agentCell = arena.makeCell();
  auto binds              = mintMetaBindSet(arena, core, progRoot, agentCell);
  ASSERT_TRUE(binds.has_value()) << binds.error();
  MetaRuntime meta(core, vm, *binds);

  const auto makeParam = [&](std::string_view name, std::string_view type) {
    const CellRef p = arena.makeCell(std::string(name));
    zigzag::expectWritten(
        arena.link(p, dims.values, Posward, arena.makeCell(std::string(type))));
    return p;
  };

  // 1. Parameterized fragment with Resolve prologue (`p * 10 + q`) + `run`.
  CellRef subHead = noCell;
  {
    const CellRef pP = makeParam("p", "Int");
    const CellRef pQ = makeParam("q", "Int");
    zigzag::expectWritten(arena.link(pP, dims.step, Posward, pQ));
    auto r1 = parseSourceToR1(arena, core, "p * 10 + q");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, pP, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    auto em = runInlangEmitter(arena, core, vm, meta, "s5:sub", *r1, pP);
    ASSERT_TRUE(em.ok) << em.error;
    subHead     = *em.head;
    std::ignore = meta.drainPendingRegisters();

    auto out = meta.runFragment(subHead, {std::int64_t{3}, std::int64_t{4}});
    EXPECT_TRUE(out.produced);
    EXPECT_EQ(intOf(*out.result), 34);
  }
  {
    const CellRef pH = makeParam("h", "Cell");
    auto r1          = parseSourceToR1(arena, core, "run(h, [3, 4])");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, pH, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    auto em = runInlangEmitter(arena, core, vm, meta, "s5:run", *r1, pH);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    // h is Cell-typed: the argument is a reference to the sub head.
    auto out = meta.runFragment(*em.head,
                                {zigzag::vortex::CellReference{subHead}});
    EXPECT_TRUE(out.produced) << out.detail;
    ASSERT_TRUE(out.result.has_value());
    EXPECT_EQ(intOf(*out.result), 34);
  }

  // 2. `while` loop + `let` + `assign`.
  {
    const CellRef pN = makeParam("n", "Int");
    auto r1          = parseSourceToR1(arena, core,
                                       "{ let i := 0; let acc := 0; "
                                                "while i < n do { i := i + 1; acc := acc + i }; "
                                                "acc }");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, pN, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    auto em = runInlangEmitter(arena, core, vm, meta, "s5:while", *r1, pN);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    auto out = meta.runFragment(*em.head, {std::int64_t{5}});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    EXPECT_EQ(intOf(*out.result), 15);
  }

  // 3. Aggregates: tuple, map + map assign, record + match.
  {
    auto r1 = parseSourceToR1(
        arena, core,
        "{ let m := Map { \"a\": 10, \"b\": 20 }; "
        "m[\"a\"] := 99; "
        "let t := (1, 2); "
        "let p := Pair { fst: 3, snd: 4 }; "
        "(m[\"a\"] ?? 0) + (m[\"b\"] ?? 0) + "
        "(match t with { (a, b) => a * 10 + b; _ => 0 }) + "
        "(match p with { Pair { fst: x, snd: y } => x + y; _ => 0 }) }");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, std::nullopt, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    auto em = runInlangEmitter(arena, core, vm, meta, "s5:aggr", *r1);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    auto out = meta.runFragment(*em.head, {});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    // 99 + 20 + 12 + 7 = 138
    EXPECT_EQ(intOf(*out.result), 138);
  }

  // 4. `match` with literal, `where` guard, `Some`/`none`, and list spread.
  {
    const CellRef pN = makeParam("n", "Int");
    auto r1          = parseSourceToR1(arena, core,
                                       "match n with { 1 => 100; "
                                                "k where k > 5 => k * 2; _ => 0 }");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, pN, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    auto em =
        runInlangEmitter(arena, core, vm, meta, "s5:match_guard", *r1, pN);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    EXPECT_EQ(intOf(
                  *meta.runFragment(*em.head, {std::int64_t{1}}).result),
              100);
    EXPECT_EQ(intOf(
                  *meta.runFragment(*em.head, {std::int64_t{7}}).result),
              14);
    EXPECT_EQ(intOf(
                  *meta.runFragment(*em.head, {std::int64_t{3}}).result),
              0);
  }
  {
    auto r1 = parseSourceToR1(
        arena, core,
        "{ let xs := [10, 20, 30]; "
        "let m := Map { \"x\": 41 }; "
        "(match xs with { [a, ...rest] => a + rest[1]; _ => 0 }) + "
        "(match m[\"x\"] with { Some(v) => v + 1; none => -1 }) + "
        "(match m[\"missing\"] with { Some(v) => v + 1; none => -1 }) }");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, std::nullopt, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    auto em = runInlangEmitter(arena, core, vm, meta, "s5:match_pat", *r1);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    auto out = meta.runFragment(*em.head, {});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    // (10 + 20) + (41 + 1) + (-1) = 71
    EXPECT_EQ(intOf(*out.result), 71);
  }

  // 5. `cells` literal path anchored at home (`List<Cell>` indexed at 1).
  {
    auto r1 = parseSourceToR1(arena, core, "(cells\"home +d.stdlib\")[1]");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, core, vm, meta, *r1, std::nullopt, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    auto em = runInlangEmitter(arena, core, vm, meta, "s5:cells", *r1);
    ASSERT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();

    auto out = meta.runFragment(*em.head, {});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    const auto *gotRef = std::get_if<zigzag::vortex::CellReference>(&*out.result);
    ASSERT_NE(gotRef, nullptr) << "got variant " << out.result->index();
    const CellRef got = gotRef->cell;
    EXPECT_NE(got, noCell);
    EXPECT_EQ(got, *arena.linked(core.home(), dims.stdlib, Posward));
  }
}

TEST(VagentExecutorTest, MemberDefSpineLetFlowsAcrossSegments) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 scope visibility: a spine body is one lexical scope the host
  // step splits into +d.step segments. `let x` lands in the first
  // scalar segment's localCells_; the frame exports it so the trailing
  // scalar segment resolves `x` to that same cell — hits reads 3 + 1.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\nagent A {\n"
                             "  var hits: Int := 0\n"
                             "  on Boot { go() }\n"
                             "  def go() {\n"
                             "    let x := 3\n"
                             "    emit Tock{}\n"
                             "    hits := x + 1\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 4);
}

TEST(VagentExecutorTest, MemberDefSpineLetChainsAcrossSegments) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The frame accumulates, not just forwards: seg2 reads seg1's `x`
  // (inherited) and exports its own `y`, so seg3 resolves both —
  // hits = y + x = (3 + 1) + 3 = 7.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\nagent A {\n"
                             "  var hits: Int := 0\n"
                             "  on Boot { go() }\n"
                             "  def go() {\n"
                             "    let x := 3\n"
                             "    emit Tock{}\n"
                             "    let y := x + 1\n"
                             "    emit Tock{}\n"
                             "    hits := y + x\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 7);
}

TEST(VagentExecutorTest, MemberDefSpineLetFlowsStringAcrossSegments) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A non-Int spine let exercises the spineLocal binding flag: the
  // shared cell is compile-time-unvalued, so the render-contract check
  // ordinary bindings get is skipped — `s` reaches the trailing
  // segment as a Str and assigns into the `label` field verbatim.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\nagent A {\n"
                             "  var label: Str := \"\"\n"
                             "  on Boot { go() }\n"
                             "  def go() {\n"
                             "    let s := \"ab\"\n"
                             "    emit Tock{}\n"
                             "    label := s\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto rec =
      varsRecord(h.ctx.arena, h.ctx.core, image->agentCell, "label", false);
  ASSERT_TRUE(rec);
  const auto holder =
      h.ctx.arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(holder);
  const auto rendered = h.ctx.core.render(*holder);
  ASSERT_TRUE(rendered);
  const auto *s = std::get_if<std::string>(&*rendered);
  ASSERT_TRUE(s);
  EXPECT_EQ(*s, "ab");
}

TEST(VagentExecutorTest, MemberDefIfGuardRunsSpineStepsOnlyWhenTrue) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 conditional steps, slice 1: statements inside `if cond then`
  // lower as spine members carrying the cond head as a `guard` — the
  // scalar bump and the host verb run only when it produces true.
  // gate(0) skips both (`0 > 0` false); gate(2) runs them (`2 > 0`
  // true), so hits lands at 1 and a single Tock emits. Before the
  // guard, the nested `emit`/call fell through to a scalar RunCall
  // against a spine root with no +d.entry. The guard head wraps the
  // test as `if n > 0 then true else false` so a comparison's
  // operand-yield still reads as a Bool verdict.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\nevent Toff\n"
                             "agent A {\n"
                             "  var hits: Int := 0\n"
                             "  on Boot {\n"
                             "    gate(0)\n"
                             "    gate(2)\n"
                             "  }\n"
                             "  def gate(n: Int) {\n"
                             "    if n > 0 then {\n"
                             "      hits := hits + 1\n"
                             "      emit Tock{}\n"
                             "    } else {\n"
                             "      emit Toff{}\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int tocks = 0, toffs = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "Tock") ++tocks;
    if (entry.payload == "Toff") ++toffs;
  }
  EXPECT_EQ(tocks, 1);
  EXPECT_EQ(toffs, 1);
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 1);
}

TEST(VagentExecutorTest, MemberDefSpineLetFeedsIfGuard) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 guard-head visibility: an `if` condition is its own fragment,
  // so `pos`/`small` must resolve through the spine frame the same way
  // segment reads do. pos > 0 holds (5 > 0) and runs the bump+emit;
  // small > 5 fails (2 > 5) and skips — hits lands at 1, one Tock.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\nevent Toff\n"
                             "agent A {\n"
                             "  var hits: Int := 0\n"
                             "  on Boot { go() }\n"
                             "  def go() {\n"
                             "    let pos := 5\n"
                             "    let small := 2\n"
                             "    if pos > 0 then {\n"
                             "      hits := hits + 1\n"
                             "      emit Tock{}\n"
                             "    }\n"
                             "    if small > 5 then {\n"
                             "      hits := hits + 10\n"
                             "      emit Toff{}\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int tocks = 0, toffs = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "Tock") ++tocks;
    if (entry.payload == "Toff") ++toffs;
  }
  EXPECT_EQ(tocks, 1);
  EXPECT_EQ(toffs, 0);
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 1);
}

TEST(VagentExecutorTest, MemberDefNestedIfGuardsAnd) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Nested `if`s AND: gate's emit member carries both cond heads, so it
  // runs only when n > 0 AND n > 1 — gate(1) passes the outer but fails
  // the inner, gate(2) passes both.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  var hits: Int := 0\n"
                             "  on Boot {\n"
                             "    gate(1)\n"
                             "    gate(2)\n"
                             "  }\n"
                             "  def gate(n: Int) {\n"
                             "    if n > 0 then {\n"
                             "      if n > 1 then {\n"
                             "        hits := hits + 1\n"
                             "        emit Tock{}\n"
                             "      }\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int emits = 0;
  for (const auto &entry : outbox)
    if (entry.kind == "emit") ++emits;
  EXPECT_EQ(emits, 1);
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 1);
}

TEST(VagentExecutorTest, MemberDefMatchLiteralArmsDispatchOnParam) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 conditional steps, slice 2: a `match` over a param subject
  // with literal patterns lowers each arm's body under guard heads —
  // the arm's `cmd == lit` test plus the negation of every earlier
  // literal, ANDed through the guards vector for first-match-wins.
  // "a"/"b"/"z" hit the first/second/wildcard arms; the wildcard's
  // negation-only guard fires only when no literal matched.
  const auto image = h.lower(
      "module demo\nevent Boot\nevent SawA\nevent SawB\nevent SawOther\n"
      "agent A {\n"
      "  on Boot {\n"
      "    dispatch(\"a\")\n"
      "    dispatch(\"b\")\n"
      "    dispatch(\"z\")\n"
      "  }\n"
      "  def dispatch(cmd: Str) {\n"
      "    match cmd with {\n"
      "      \"a\" => { emit SawA{} }\n"
      "      \"b\" => { emit SawB{} }\n"
      "      _ => { emit SawOther{} }\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int sawA = 0, sawB = 0, sawOther = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "SawA") ++sawA;
    if (entry.payload == "SawB") ++sawB;
    if (entry.payload == "SawOther") ++sawOther;
  }
  EXPECT_EQ(sawA, 1);
  EXPECT_EQ(sawB, 1);
  EXPECT_EQ(sawOther, 1);
}

TEST(VagentExecutorTest, MemberDefMatchOnPendingSpineLetSubject) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 non-param match subject: `let x` sits in the scalar run ahead of
  // the match, so it exports to the spine frame on the match's own
  // flushRun and every arm guard reads the shared cell — x == 2 fires
  // the second arm only.
  const auto image = h.lower(
      "module demo\nevent Boot\nevent SawOne\nevent SawTwo\nevent SawOther\n"
      "agent A {\n"
      "  on Boot { go() }\n"
      "  def go() {\n"
      "    let x := 2\n"
      "    match x with {\n"
      "      1 => { emit SawOne{} }\n"
      "      2 => { emit SawTwo{} }\n"
      "      _ => { emit SawOther{} }\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int sawOne = 0, sawTwo = 0, sawOther = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "SawOne") ++sawOne;
    if (entry.payload == "SawTwo") ++sawTwo;
    if (entry.payload == "SawOther") ++sawOther;
  }
  EXPECT_EQ(sawOne, 0);
  EXPECT_EQ(sawTwo, 1);
  EXPECT_EQ(sawOther, 0);
}

TEST(VagentExecutorTest, MemberDefMatchOnExportedSpineLetSubject) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Same subject, but a host step seals `let x` into its own segment
  // first — the match reads it back through spineBindings rather than
  // the pending run. The emit Marker proves the segment boundary.
  const auto image = h.lower(
      "module demo\nevent Boot\nevent Marker\nevent SawOne\nevent SawTwo\n"
      "event SawOther\n"
      "agent A {\n"
      "  on Boot { go() }\n"
      "  def go() {\n"
      "    let x := 2\n"
      "    emit Marker{}\n"
      "    match x with {\n"
      "      1 => { emit SawOne{} }\n"
      "      2 => { emit SawTwo{} }\n"
      "      _ => { emit SawOther{} }\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int marker = 0, sawOne = 0, sawTwo = 0, sawOther = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "Marker") ++marker;
    if (entry.payload == "SawOne") ++sawOne;
    if (entry.payload == "SawTwo") ++sawTwo;
    if (entry.payload == "SawOther") ++sawOther;
  }
  EXPECT_EQ(marker, 1);
  EXPECT_EQ(sawOne, 0);
  EXPECT_EQ(sawTwo, 1);
  EXPECT_EQ(sawOther, 0);
}

TEST(VagentExecutorTest, MemberDefMatchOnReassignedSpineLetFreezesScrutinee) {
  ExecutorHarness h;
  VagentExecutor exec;
  // `let` is writable and arm 1 reassigns x, so the stable-subject path
  // declines — but the scrutinee temporary freezes x = 1 at match entry,
  // so only the `1` arm fires even though its body leaves x = 9. The
  // freeze is what keeps the later `2`/`_` guards from re-reading the
  // rewritten x and double-firing.
  const auto image = h.lower(
      "module demo\nevent Boot\nevent SawOne\nevent SawTwo\nevent SawOther\n"
      "agent A {\n"
      "  on Boot { go() }\n"
      "  def go() {\n"
      "    let x := 1\n"
      "    match x with {\n"
      "      1 => { x := 9; emit SawOne{} }\n"
      "      2 => { emit SawTwo{} }\n"
      "      _ => { emit SawOther{} }\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int sawOne = 0, sawTwo = 0, sawOther = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "SawOne") ++sawOne;
    if (entry.payload == "SawTwo") ++sawTwo;
    if (entry.payload == "SawOther") ++sawOther;
  }
  EXPECT_EQ(sawOne, 1);
  EXPECT_EQ(sawTwo, 0);
  EXPECT_EQ(sawOther, 0);
}

TEST(VagentExecutorTest, MemberDefMatchOnComputedSpineSubject) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 non-param match subject, computed form: `x + 1` is pure over a
  // spine let no arm assigns, so every arm guard re-evaluates it to the
  // same 5 — the `5` arm fires, not `4` or the wildcard.
  const auto image = h.lower(
      "module demo\nevent Boot\nevent SawFour\nevent SawFive\nevent SawOther\n"
      "agent A {\n"
      "  on Boot { go() }\n"
      "  def go() {\n"
      "    let x := 4\n"
      "    match x + 1 with {\n"
      "      4 => { emit SawFour{} }\n"
      "      5 => { emit SawFive{} }\n"
      "      _ => { emit SawOther{} }\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int sawFour = 0, sawFive = 0, sawOther = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "SawFour") ++sawFour;
    if (entry.payload == "SawFive") ++sawFive;
    if (entry.payload == "SawOther") ++sawOther;
  }
  EXPECT_EQ(sawFour, 0);
  EXPECT_EQ(sawFive, 1);
  EXPECT_EQ(sawOther, 0);
}

TEST(VagentExecutorTest, MemberDefMatchOnFieldSubjectFreezesScrutinee) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 scrutinee temporary: `n` is a mutable agent field, so it can't
  // ride the stable-subject path — but freezing it into `let _match0`
  // before the match means every arm guard reads the value n held at
  // match entry (2), not the 5 arm 1's body leaves behind. Without the
  // freeze, arm 2's `n == 5` guard and arm 1's `not (n == 2)` negation
  // would both re-read n = 5 and SawFive would double-fire. hits := n
  // afterwards confirms arm 1 did run and reassign the field.
  const auto image = h.lower(
      "module demo\nevent Boot\nevent SawTwo\nevent SawFive\nevent SawOther\n"
      "agent A {\n"
      "  var n: Int := 2\n"
      "  var hits: Int := 0\n"
      "  on Boot { go() }\n"
      "  def go() {\n"
      "    match n with {\n"
      "      2 => { emit SawTwo{}; n := 5 }\n"
      "      5 => { emit SawFive{} }\n"
      "      _ => { emit SawOther{} }\n"
      "    }\n"
      "    hits := n\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int sawTwo = 0, sawFive = 0, sawOther = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "SawTwo") ++sawTwo;
    if (entry.payload == "SawFive") ++sawFive;
    if (entry.payload == "SawOther") ++sawOther;
  }
  EXPECT_EQ(sawTwo, 1);
  EXPECT_EQ(sawFive, 0);
  EXPECT_EQ(sawOther, 0);
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 5);
}

TEST(VagentExecutorTest, MemberDefMatchInBranchSkipsScrutineeSideEffect) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Regression: the scrutinee temporary may only fire for a match that
  // executes unconditionally. `pick()` has a side effect, and the match
  // sits in an `if` branch that never runs — gating the temp on the
  // scalar-run accumulator (runGuards, empty here) instead of the
  // branch context (guards) would have minted an unguarded
  // `let _match0 := pick()` segment and called pick() anyway. With the
  // correct gate the match stays scalar under the branch guard, so
  // calls stays 0.
  const auto image =
      h.lower("module demo\nevent Boot\nevent SawTwo\nevent SawOther\n"
              "agent A {\n"
              "  var calls: Int := 0\n"
              "  var gate: Int := 0\n"
              "  on Boot { go() }\n"
              "  def pick(): Int {\n"
              "    calls := calls + 1\n"
              "    2\n"
              "  }\n"
              "  def go() {\n"
              "    if gate > 0 then {\n"
              "      match pick() with {\n"
              "        2 => { emit SawTwo{} }\n"
              "        _ => { emit SawOther{} }\n"
              "      }\n"
              "    }\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "calls"), 0);
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  for (const auto &entry : outbox) EXPECT_NE(entry.payload, "SawTwo");
}

TEST(VagentExecutorTest, MemberDefMatchInBranchFreezesScrutineeWhenActive) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The branch-nested scrutinee: `match pick()` inside `if gate > 0`
  // freezes pick()'s result into `_match0` under the branch guard, so
  // the effectful subject runs exactly once — not once per arm guard —
  // and only when the branch is taken. gate = 1 takes the branch:
  // pick() is called once (calls == 1), the `2` arm fires SawTwo, and
  // the wildcard stays silent because _match0 == 2.
  const auto image =
      h.lower("module demo\nevent Boot\nevent SawTwo\nevent SawOther\n"
              "agent A {\n"
              "  var calls: Int := 0\n"
              "  var gate: Int := 1\n"
              "  on Boot { go() }\n"
              "  def pick(): Int {\n"
              "    calls := calls + 1\n"
              "    2\n"
              "  }\n"
              "  def go() {\n"
              "    if gate > 0 then {\n"
              "      match pick() with {\n"
              "        2 => { emit SawTwo{} }\n"
              "        _ => { emit SawOther{} }\n"
              "      }\n"
              "    }\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "calls"), 1);
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int sawTwo = 0, sawOther = 0;
  for (const auto &entry : outbox) {
    if (entry.payload == "SawTwo") ++sawTwo;
    if (entry.payload == "SawOther") ++sawOther;
  }
  EXPECT_EQ(sawTwo, 1);
  EXPECT_EQ(sawOther, 0);
}

TEST(VagentExecutorTest, MemberDefMatchDuplicateLiteralFirstMatchWins) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The negation guards are what make first-match-wins hold when two
  // arms' literals coincide: dup(1) matches both `1` patterns, but the
  // second arm's guard ANDs `not (n == 1)` from the first, so only
  // First emits. dup(7) matches nothing literal and takes the
  // wildcard. Without the accumulated negations both `1` arms would
  // fire.
  const auto image =
      h.lower("module demo\nevent Boot\nevent First\nevent Second\nevent Wild\n"
              "agent A {\n"
              "  on Boot {\n"
              "    dup(1)\n"
              "    dup(7)\n"
              "  }\n"
              "  def dup(n: Int) {\n"
              "    match n with {\n"
              "      1 => { emit First{} }\n"
              "      1 => { emit Second{} }\n"
              "      _ => { emit Wild{} }\n"
              "    }\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int first = 0, second = 0, wild = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "First") ++first;
    if (entry.payload == "Second") ++second;
    if (entry.payload == "Wild") ++wild;
  }
  EXPECT_EQ(first, 1);
  EXPECT_EQ(second, 0);
  EXPECT_EQ(wild, 1);
}

TEST(VagentExecutorTest, MemberDefMatchWhereGuardFiltersArm) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A `where` guard on a literal arm is one more Bool head ANDed in.
  // It sees only params and fields — literal patterns bind nothing —
  // so `n > threshold` resolves the agent field through the same
  // guard-head scope an `if` condition uses. route(5) with
  // threshold 3 takes the guarded arm; after `threshold := 10` the
  // same call falls to the plain `5` arm; route(9) hits the wildcard.
  const auto image = h.lower(
      "module demo\nevent Boot\nevent BigFive\nevent Five\nevent Other\n"
      "agent A {\n"
      "  var threshold: Int := 3\n"
      "  on Boot {\n"
      "    route(5)\n"
      "    threshold := 10\n"
      "    route(5)\n"
      "    route(9)\n"
      "  }\n"
      "  def route(n: Int) {\n"
      "    match n with {\n"
      "      5 where n > threshold => { emit BigFive{} }\n"
      "      5 => { emit Five{} }\n"
      "      _ => { emit Other{} }\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int bigFive = 0, five = 0, other = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "BigFive") ++bigFive;
    if (entry.payload == "Five") ++five;
    if (entry.payload == "Other") ++other;
  }
  EXPECT_EQ(bigFive, 1);
  EXPECT_EQ(five, 1);
  EXPECT_EQ(other, 1);
}

TEST(VagentExecutorTest, MemberDefMatchNestsInsideIfBranch) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Composition: a match inside an `if` branch ANDs the branch guard
  // with each arm's heads, and statements after the match still run.
  // pick(3) enters the branch and hits arm `3`; pick(9) enters but
  // matches only the empty wildcard; pick(-1) fails `n >= 0` and skips
  // the branch entirely. Every call still emits the trailing Done.
  const auto image =
      h.lower("module demo\nevent Boot\nevent ArmThree\nevent Done\n"
              "agent A {\n"
              "  on Boot {\n"
              "    pick(3)\n"
              "    pick(9)\n"
              "    pick(-1)\n"
              "  }\n"
              "  def pick(n: Int) {\n"
              "    if n >= 0 then {\n"
              "      match n with {\n"
              "        3 => { emit ArmThree{} }\n"
              "        _ => { }\n"
              "      }\n"
              "    }\n"
              "    emit Done{}\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int armThree = 0, done = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "ArmThree") ++armThree;
    if (entry.payload == "Done") ++done;
  }
  EXPECT_EQ(armThree, 1);
  EXPECT_EQ(done, 3);
}

TEST(VagentExecutorTest, OnClauseIfGuardRunsSpineSteps) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The same per-member guard path serves `on` clause bodies: Poke's
  // `if n > 0` reads the agent field n (Boot seeds it to 5), so the
  // guarded emit fires — an on-clause spine if, not just a member def's.
  const auto image =
      h.lower("module demo\nevent Boot\nevent Poke\nevent Tock\nevent Toff\n"
              "agent A {\n"
              "  var n: Int := 0\n"
              "  on Boot { n := 5 }\n"
              "  on Poke {\n"
              "    if n > 0 then {\n"
              "      emit Tock{}\n"
              "    } else {\n"
              "      emit Toff{}\n"
              "    }\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  ASSERT_TRUE(exec(h.execution("Poke"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int tocks = 0, toffs = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "Tock") ++tocks;
    if (entry.payload == "Toff") ++toffs;
  }
  EXPECT_EQ(tocks, 1);
  EXPECT_EQ(toffs, 0);
}

TEST(VagentExecutorTest, MemberDefBareBlockRunsSpineSteps) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A bare `{ … }` grouping block is transparent to the spine: the emit
  // inside lowers as an ordinary host-step member rather than collapsing
  // into a scalar segment that would stub it against a spine root.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  on Boot { gate() }\n"
                             "  def gate() {\n"
                             "    {\n"
                             "      emit Tock{}\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int emits = 0;
  for (const auto &entry : outbox)
    if (entry.kind == "emit") ++emits;
  EXPECT_EQ(emits, 1);
}

TEST(VagentExecutorTest, MemberDefElseIfChainRunsCorrectArm) {
  ExecutorHarness h;
  VagentExecutor exec;
  // `else if` is an else-block holding another `if`: gate(1) fails the
  // first test but passes the second, so only the middle arm's emit
  // fires — the chain lowers as nested guards that AND correctly.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\nevent Toff\n"
                             "agent A {\n"
                             "  on Boot {\n"
                             "    gate(0)\n"
                             "    gate(1)\n"
                             "    gate(2)\n"
                             "  }\n"
                             "  def gate(n: Int) {\n"
                             "    if n > 1 then {\n"
                             "      emit Tock{}\n"
                             "    } else if n > 0 then {\n"
                             "      emit Toff{}\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int tocks = 0, toffs = 0;
  for (const auto &entry : outbox) {
    if (entry.kind != "emit") continue;
    if (entry.payload == "Tock") ++tocks;
    if (entry.payload == "Toff") ++toffs;
  }
  EXPECT_EQ(tocks, 1);
  EXPECT_EQ(toffs, 1);
}

TEST(VagentExecutorTest, MemberDefSpineRecursionThroughIfGuard) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A spine-bodied def recursing through a statement-position member
  // call inside an `if` guard: countdown(3) should emit three Tocks and
  // land hits at 3 — each level re-enters runSpine with n-1.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  var hits: Int := 0\n"
                             "  on Boot { countdown(3) }\n"
                             "  def countdown(n: Int) {\n"
                             "    if n > 0 then {\n"
                             "      hits := hits + 1\n"
                             "      emit Tock{}\n"
                             "      countdown(n - 1)\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  int emits = 0;
  for (const auto &entry : outbox)
    if (entry.kind == "emit") ++emits;
  EXPECT_EQ(emits, 3);
  EXPECT_EQ(h.varInt(image->agentCell, "hits"), 3);
}

TEST(VagentExecutorTest, MemberDefValuePositionBindsFieldTail) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §5.2 slice 2: `x := helper()` where helper is spine-bodied and x
  // is an agent Field lowers as a member:call whose result/out binds
  // runSpine's scalar tail onto the agent's vars record — the same
  // channel host-verb hoists use. The trailing scalar segment lowers
  // with the def's result type so the tail carries the declared value
  // (40), not Unit.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  var total: Int := 0\n"
                             "  on Boot { total := compute() }\n"
                             "  def compute(): Int {\n"
                             "    emit Tock{}\n"
                             "    40\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  bool sawEmit = false;
  for (const auto &entry : outbox)
    if (entry.kind == "emit") sawEmit = true;
  EXPECT_TRUE(sawEmit);
  EXPECT_EQ(h.varInt(image->agentCell, "total"), 40);
}

TEST(VagentExecutorTest, MemberDefValuePositionNestedTailIsolated) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The tail slot is per-invocation: `outer`'s own value-position call
  // to `mid` must not clobber when `mid` internally calls `leaf`. Each
  // member:call hands runSpine its own tailOut, so nested spines keep
  // independent returns — outer still lands mid's 20, not leaf's 7.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  var a: Int := 0\n"
                             "  var b: Int := 0\n"
                             "  on Boot {\n"
                             "    a := mid()\n"
                             "    b := leaf()\n"
                             "  }\n"
                             "  def leaf(): Int {\n"
                             "    emit Tock{}\n"
                             "    7\n"
                             "  }\n"
                             "  def mid(): Int {\n"
                             "    emit Tock{}\n"
                             "    leaf_val := leaf()\n"
                             "    20\n"
                             "  }\n"
                             "  var leaf_val: Int := 0\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "a"), 20);
  EXPECT_EQ(h.varInt(image->agentCell, "b"), 7);
  EXPECT_EQ(h.varInt(image->agentCell, "leaf_val"), 7);
}

TEST(VagentExecutorTest, MemberDefValuePositionMarshalsArgs) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Value-position with arguments: `doubled := scale(21)` marshals the
  // arg through the member:call payload exactly like a statement-position
  // call, binds param n, and returns the spine tail computed from it —
  // 21 * 2 = 42 lands on the Field.
  const auto image = h.lower("module demo\nevent Boot\nevent Tock\n"
                             "agent A {\n"
                             "  var doubled: Int := 0\n"
                             "  on Boot { doubled := scale(21) }\n"
                             "  def scale(n: Int): Int {\n"
                             "    emit Tock{}\n"
                             "    n * 2\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "doubled"), 42);
}

TEST(VagentExecutorTest, MemberDefValuePositionBindsRefTailAsReference) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A spine `def` returning a ref-carrying type (Cell) bound via
  // value-position stores the tail as a typed reference, so the field
  // survives the next arena fold. The tail's producing head carries the
  // declared result type refTypedResult reads.
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Tick\n"
                             "event Tock\n"
                             "agent A {\n"
                             "  var src: Cell := agent_cell()\n"
                             "  var out: Cell := agent_cell()\n"
                             "  var outtext: Str := \"\"\n"
                             "  def ping(): Int {\n"
                             "    emit Tock{}\n"
                             "    7\n"
                             "  }\n"
                             "  def fetch_cell(): Cell {\n"
                             "    ping()\n"
                             "    src\n"
                             "  }\n"
                             "  on Tick {\n"
                             "    src := make_cell(\"srcval\")\n"
                             "    out := fetch_cell()\n"
                             "    outtext := zz.text_of(out)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));

  // `out` holds `src`'s cell — a make_cell("srcval") payload, not the
  // agent_cell() it was initialised with — read back through text_of.
  const auto outtext =
      varsRecord(arena, core, image->agentCell, "outtext", false);
  ASSERT_TRUE(outtext);
  const auto outtextVal =
      arena.linked(*outtext, core.dims().values, DimVector::POS);
  ASSERT_TRUE(outtextVal);
  EXPECT_EQ(arena.textOf(*outtextVal), "srcval");

  // The value-position bind ran storeVarRef: `out`'s var.slot holder
  // carries the d.mesh.relocation mark naming the referent — storeVar
  // would have left a bare int64 that dead-reads on the next fold. `src`
  // took the same ref path through the make_cell host-verb hoist, so both
  // holders mark the same make_cell("srcval") cell — distinct from the
  // agent_cell() `out` was initialised with.
  const auto slotOf = [&](std::string_view name) -> CellRef {
    const auto rec = varsRecord(arena, core, image->agentCell, name, false);
    if (!rec) return zigzag::noCell;
    return arena.linked(*rec, core.dims().values, DimVector::POS)
        .value_or(zigzag::noCell);
  };
  const auto srcHolder = slotOf("src");
  const auto outHolder = slotOf("out");
  ASSERT_NE(srcHolder, zigzag::noCell);
  ASSERT_NE(outHolder, zigzag::noCell);
  // A holder naming a cell is a typed reference cell, which promote
  // relocates by what it names, so no relocation mark rides beside it.
  const auto outTarget = arena.handleTarget(outHolder);
  ASSERT_TRUE(outTarget)
      << "the ref-typed value-position bind stored no cell reference";
  EXPECT_EQ(outTarget, arena.handleTarget(srcHolder));
  EXPECT_NE(*outTarget, image->agentCell);
}

TEST(VagentExecutorTest, MemberAnswerHostVerbBodyRefusesNotSpines) {
  ExecutorHarness h;
  // A spine-bodied `answer` now lowers and runs — ask-dispatch branches
  // on the `+d.entry` discriminator and runSpine's the +d.step root,
  // binding the scalar tail as the reply (AskRunsASpineBodiedAnswer…).
  // What still refuses is an answer whose spine need is *impure*: this
  // body's `poke()` call reaches a `def` carrying `emit`, so the
  // frontend's transitive-purity gate rejects the answer before
  // lowering — "called method is not transitively pure". The gate is
  // the whole story now; there is no lowering backstop left because
  // ask-dispatch can run every spine that clears it.
  const auto image = h.lower("module demo\nevent Tick\nagent A {\n"
                             "  answer q(): Int { poke(); 42 }\n"
                             "  def poke() { emit Tock{} }\n"
                             "  on Tick { }\n"
                             "}");
  EXPECT_FALSE(image);
}

TEST(VagentExecutorTest, LexerScanFragmentShapesRunInMemberDefs) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Stdlib-plan P1 behaviour spot-check: the lexer.vagent rewrite's
  // shapes — `c ? is_x()` in an else-if dispatch chain, the inlined
  // `rest ? (tab(many(SET)) | "")` scan form in let/tail positions, and
  // the recursive `c ? is_whitespace()` guard — all fire through member
  // defs. Charset vars are SCREAMING_CASE per the canonical-set rule.
  const auto image =
      h.lower("module demo\nimport std:goal (tab, move, many, match, upto,"
              " any, pos)\nevent Tick\n"
              "agent A {\n"
              "  var kind_a: Str := \"\"\n"
              "  var kind_b: Str := \"\"\n"
              "  var kind_c: Str := \"\"\n"
              "  var text: Str := \"\"\n"
              "  var skipped: Int := 0\n"
              "  var IDENT_PART_CHARS: Str := \"abc_019\"\n"
              "  var DIGITS: Str := \"0123456789\"\n"
              "  def is_ident_start(): Int { any(\"abc_\") }\n"
              "  def is_digit(): Int { any(DIGITS) }\n"
              "  def is_whitespace(): Int { any(\" \\t\") }\n"
              "  def classify(src: Str): Str {\n"
              "    let rest := src\n"
              "    let c := str_slice(rest, 0, 1)\n"
              "    if c ? is_ident_start() then {\n"
              "      \"Identifier\"\n"
              "    } else if c ? is_digit() then {\n"
              "      \"Integer\"\n"
              "    } else {\n"
              "      \"Other\"\n"
              "    }\n"
              "  }\n"
              "  def scan_ident(src: Str): Str {\n"
              "    src ? (tab(many(IDENT_PART_CHARS)) | \"\")\n"
              "  }\n"
              "  def skip_ws(src: Str, p: Int, len: Int): Int {\n"
              "    if p >= len then {\n"
              "      p\n"
              "    } else {\n"
              "      let rest := str_slice(src, p, len)\n"
              "      let c := str_slice(rest, 0, 1)\n"
              "      if c ? is_whitespace() then {\n"
              "        skip_ws(src, p + 1, len)\n"
              "      } else {\n"
              "        p\n"
              "      }\n"
              "    }\n"
              "  }\n"
              "  on Tick {\n"
              "    kind_a := classify(\"abc\")\n"
              "    kind_b := classify(\"5x\")\n"
              "    kind_c := classify(\"!\")\n"
              "    text := scan_ident(\"abc019x\")\n"
              "    skipped := skip_ws(\"  \\tabc\", 0, 6)\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto varStr = [&](const char *name) -> std::string {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return {};
    const auto holder =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!holder) return {};
    const auto rendered = h.ctx.core.render(*holder);
    if (!rendered) return {};
    if (const auto *s = std::get_if<std::string>(&*rendered)) return *s;
    return {};
  };
  EXPECT_EQ(varStr("kind_a"), "Identifier");
  EXPECT_EQ(varStr("kind_b"), "Integer");
  EXPECT_EQ(varStr("kind_c"), "Other");
  EXPECT_EQ(varStr("text"), "abc019");
  EXPECT_EQ(h.varInt(image->agentCell, "skipped"), 3);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BoolNegationUsesNeqTrueNoteEqFalse) {
  ExecutorHarness h;
  VagentExecutor exec;
  // Stdlib-plan P2 repair idiom: `x == false` can never hold — it yields
  // false on match and the Bool condition gate then fails — so "is
  // false" tests spell `x != true` (yields true on differ, fails on
  // equal). Assert-fact slot allocation in mind.vagent depends on it.
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "agent A {\n"
              "  var hit_a: Int := 0\n"
              "  var hit_b: Int := 0\n"
              "  var hit_c: Int := 0\n"
              "  def is_free(flag: Bool): Bool { flag != true }\n"
              "  def negate(flag: Bool): Bool {\n"
              "    if flag then false else true\n"
              "  }\n"
              "  on Tick {\n"
              "    if is_free(false) then hit_a := 1\n"
              "    if is_free(true) then hit_b := 1\n"
              "    if negate(false) then hit_c := 7\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "hit_a"), 1);
  EXPECT_EQ(h.varInt(image->agentCell, "hit_b"), 0);
  EXPECT_EQ(h.varInt(image->agentCell, "hit_c"), 7);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, EmitInAndForMarshalOntoSeparateFields) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Ping\n"
              "agent A { on Tick { emit Ping{} in inner for parent } }");
  ASSERT_TRUE(image);

  const auto outcome = exec(h.execution("Tick"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());

  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Ping");
  // `in` is the delivery scope, `for` the recipients — the record
  // carries both; the adapter reads target as the delivery address.
  EXPECT_EQ(outbox[0].scope, "inner");
  EXPECT_EQ(outbox[0].target, "parent");
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, DrainReadsTheOutboxAndDuplicatesAreDetectable) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Tock\n"
                             "agent A { on Tick { emit Tock{} } }");
  ASSERT_TRUE(image);

  const auto outcome = exec(h.execution("Tick"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());

  // §3.7's drain is adapter C++ — pure rankAfter/linked reads after
  // commit, consumeWork-free by construction.
  const auto first =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(first.size(), 1u);
  EXPECT_EQ(first[0].kind, "emit");
  EXPECT_EQ(first[0].payload, "Tock");
  EXPECT_EQ(first[0].id,
            std::format("{}:{}:{}", std::hash<std::string>{}("A"), 1, 0));

  // Entries persist: a re-drain returns the same id, which is what the
  // host binding compares to flag a duplicate rather than double-act.
  const auto second =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(second.size(), 1u);
  EXPECT_EQ(second[0].id, first[0].id);
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AdoptMintsAnIntentionAndRunsItsSpine) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\npredicate weather(s: Str)\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { believe weather(\"fog\") }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  const auto outcome = exec(h.execution("Tick"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());

  // The adopt host step minted the intention; settle ran the plan's
  // one-member spine — the belief landed, and the intention retired.
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  EXPECT_TRUE(meta.believes("weather",
                            termOf(h.ctx, "weather", {arena.makeCell("fog")})));
  const auto intentDim = h.ctx.core.findOrMintDimension("d.intention");
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, intentDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AwaitSuspendsAndTheWakeResumes) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Grant\nevent Done\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { await Grant as g within 5s; emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Turn 1 — Tick adopts; the spine's first member is the await host
  // step: the intention parks (waiting, step index past the member)
  // and Done does *not* emit yet.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  {
    const auto parked = zigzag::rankAfter(arena, image->agentCell, iDim) |
                        std::ranges::to<std::vector>();
    ASSERT_EQ(parked.size(), 1u);
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    ASSERT_TRUE(binds);
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    EXPECT_EQ(meta.intentionField(parked.front(), "waiting"), 1);
    EXPECT_EQ(meta.intentionField(parked.front(), "ready"), 0);
    EXPECT_EQ(meta.intentionField(parked.front(), "awaitDeadline"), 6);
  }
  EXPECT_TRUE(
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell).empty());

  // Turn 2 — a bare wake finds no Grant in the journal: still parked.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ((zigzag::rankAfter(arena, image->agentCell, iDim) |
             std::ranges::to<std::vector>())
                .size(),
            1u);

  // Turn 3 — Grant journals, dispatch finds no handler, and the settle
  // walker's match links +d.evidence, readies the intention, and the
  // resumed spine emits Done and retires.
  ASSERT_TRUE(exec(h.execution("Grant"), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AwaitGuardFiltersTheWakePercept) {
  ExecutorHarness h;
  VagentExecutor exec;
  // `await Grant as g [g.ok > 5]`: the bracket is a wake filter —
  // a Grant whose `ok` fails the guard leaves the intention parked
  // and the scan keeps looking, so a later matching percept still
  // resumes the plan.
  const auto image =
      h.lower("module demo\nevent Tick\nevent Grant { ok: Int }\n"
              "event Done\ngoal Work() perform\n"
              "agent A {\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work {"
              " await Grant as g [g.ok > 5] within 9s; emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  const auto grant = [&](std::int64_t ok) {
    const auto field = arena.makeCell(std::to_string(ok));
    zigzag::expectWritten(arena.setValueBits(field, xanadu::ValueKind::Int64,
                                             std::bit_cast<std::uint64_t>(ok)));
    return recordOf(h.ctx, "Grant", {{"ok", field}});
  };

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_EQ((zigzag::rankAfter(arena, image->agentCell, iDim) |
             std::ranges::to<std::vector>())
                .size(),
            1u);

  // Grant{ok: 2} fails the guard — still parked, no Done.
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "Grant",
                        .payloadCell = grant(2)});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ((zigzag::rankAfter(arena, image->agentCell, iDim) |
             std::ranges::to<std::vector>())
                .size(),
            1u);
  EXPECT_TRUE(
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell).empty());

  // Grant{ok: 9} satisfies it — the scan skips the first percept on
  // the guard and resumes on the second.
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "Grant",
                        .payloadCell = grant(9)});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

// V1d: an await names the fields it waits on. A record inside the await term
// is an open pattern, so a fact that carries more fields, in another order,
// satisfies it, and one with a different value does not.
TEST(VagentExecutorTest, AwaitOnAFieldSubsetWakesOnAFullerFact) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "record Loc { x: Int }\npredicate seen(at: Cell)\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { await seen(Loc{x: 9}) within 9s;"
              " emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena      = h.ctx.arena;
  const auto iDim  = h.ctx.core.findOrMintDimension("d.intention");
  const auto typed = [&](std::int64_t n) { return arena.makeScalarCell(n); };
  // Loc is declared with x alone; the delivered fact carries a y as well,
  // first.
  const auto tell = [&](std::int64_t x) {
    const auto where =
        recordOf(h.ctx, "Loc", {{"y", typed(3)}, {"x", typed(x)}});
    exec.deliver(arena, h.ctx.core,
                 Delivery{.agent       = image->agentCell,
                          .kind        = "tell",
                          .payloadCell = termOf(h.ctx, "seen", {where}),
                          .sender      = image->agentCell});
    ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  };
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto parked = [&] {
    return (zigzag::rankAfter(arena, image->agentCell, iDim) |
            std::ranges::to<std::vector>())
        .size();
  };
  ASSERT_EQ(parked(), 1u);

  tell(2);
  EXPECT_EQ(parked(), 1u) << "a different value must not wake it";
  tell(9);
  EXPECT_EQ(parked(), 0u);
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, FaultBackoffRetriesThenDropWhenCancels) {
  ExecutorHarness h;
  // backoff=0 turns the park into a next-turn retry; the cap of two
  // faults reaches the drop boundary on the third settle.
  VagentExecutor exec{[](std::string_view key) -> std::optional<std::int64_t> {
    if (key == "vagent.intention_backoff") return 0;
    if (key == "vagent.max_intention_faults") return 2;
    return std::nullopt;
  }};
  const auto image = h.lower("module demo\nevent Tick\n"
                             "goal Work() perform { drop when true == true }\n"
                             "goal Missing() perform\n"
                             "agent A {\n"
                             "  on Tick { adopt Work() }\n"
                             "  plan w for Work { adopt Missing() }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  const auto field = [&](std::string_view name) {
    const auto parked = zigzag::rankAfter(arena, image->agentCell, iDim) |
                        std::ranges::to<std::vector>();
    if (parked.empty()) return std::optional<std::int64_t>{};
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    return meta.intentionField(parked.front(), name);
  };

  // Turn 1 — adopt runs; the plan's adopt of a plan-less goal fails:
  // faults=1, faulted, blocked_until=turn (backoff 0).
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(field("faults"), 1);
  EXPECT_EQ(field("faulted"), 1);

  // Turn 2 — backoff expired: the same member retries and fails,
  // faults=2 — at the cap next settle.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(field("faults"), 2);

  // Turn 3 — at the cap the goal's `drop when true` is the
  // reconsideration boundary: the intention drops off the rank.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AchieveDelegatesAndTheChildsRetireResumes) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "goal Outer() perform\ngoal Inner() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  plan o for Outer { achieve Inner(); emit Done{} }\n"
              "  plan i for Inner { }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Turn 1 — adopt Outer; the spine's achieve parks the parent and
  // mints the child: two records on the rank, Done not yet emitted.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  {
    const auto live = zigzag::rankAfter(arena, image->agentCell, iDim) |
                      std::ranges::to<std::vector>();
    ASSERT_EQ(live.size(), 2u);
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    // The parent (rank-first, adopted before the child was minted)
    // is the delegated one.
    EXPECT_EQ(meta.intentionField(live.front(), "delegated"), 1);
    EXPECT_EQ(meta.intentionField(live.front(), "ready"), 0);
  }
  EXPECT_TRUE(
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell).empty());

  // Turn 2 — the child's empty body retires and wakes the delegator;
  // only the parent remains, ready to step.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  {
    const auto live = zigzag::rankAfter(arena, image->agentCell, iDim) |
                      std::ranges::to<std::vector>();
    ASSERT_EQ(live.size(), 1u);
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    EXPECT_EQ(meta.intentionField(live.front(), "ready"), 1);
  }

  // Turn 3 — the resumed spine emits Done and the parent retires.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AchieveGoalFaultsWhenSucceedWhenFails) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "goal Work() achieve { succeed when 1 == 2 }\n"
                             "agent A {\n"
                             "  on Tick { adopt Work() }\n"
                             "  plan w for Work { }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // The empty plan "completes" — but an achieve goal's end without
  // `succeed when` is a failed plan: the intention faults onto the
  // ladder instead of retiring.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto live = zigzag::rankAfter(arena, image->agentCell, iDim) |
                    std::ranges::to<std::vector>();
  ASSERT_EQ(live.size(), 1u);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds);
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  EXPECT_EQ(meta.intentionField(live.front(), "faulted"), 1);
  EXPECT_EQ(meta.intentionField(live.front(), "faults"), 1);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, TellStagesACrossAgentAssertionInTheOutbox) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "predicate reading(s: Str, v: Int)\n"
              "agent A { on Tick { tell parent reading(\"left\", 4) } }");
  ASSERT_TRUE(image);

  const auto outcome = exec(h.execution("Tick"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());

  // §3.7 staging: the tell is an outbox record with the peer on
  // target and the marshaled term on payload — receiver-side assert
  // is the adapter's delivery work.
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "tell");
  EXPECT_EQ(outbox[0].target, "parent");
  EXPECT_EQ(outbox[0].payload, "reading");
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, TellComputedTermArgHoists) {
  // §5.2: a computed arg inside a tell's term payload freezes into
  // `let _emit<N>` like an emit field — `reading("left", x + 1)` keeps
  // its term shape while `x + 1` becomes a spine-let temp; x=5 → 6.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "predicate reading(s: Str, v: Int)\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    tell parent reading(\"left\", x + 1)\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena        = h.ctx.arena;
  const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
  const auto entries = zigzag::rankAfter(arena, img->agentCell, outbox) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(entries.size(), 1u);
  const auto rec = varsRecord(arena, h.ctx.core, entries[0], "payload", false);
  ASSERT_TRUE(rec);
  const auto ps = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(ps && namedCell(arena, *ps));
  const auto payload = *namedCell(arena, *ps);
  const auto args = h.ctx.core.vlog().argumentsOf(payload);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(arena.textOf(args[0]), "left");
  EXPECT_EQ(arena.asInt64(args[1]).value_or(-1), 6);
}

TEST(VagentExecutorTest, GuardedTellComputedTermArgHoists) {
  // The guarded path is verb-agnostic — a computed tell arg inside an
  // `if` branch gets the same force-export segment as a guarded emit,
  // gated by spineFrameResolvable on the top-level `x`.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "predicate reading(s: Str, v: Int)\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    if x > 0 then {\n"
                           "      tell parent reading(\"left\", x + 1)\n"
                           "    }\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena        = h.ctx.arena;
  const auto outbox  = h.ctx.core.findOrMintDimension("d.outbox");
  const auto entries = zigzag::rankAfter(arena, img->agentCell, outbox) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(entries.size(), 1u);
}

TEST(VagentExecutorTest, BelieveComputedTermArgHoists) {
  // §5.2: believe's ground term arg gets the same `_emit<N>` hoist —
  // `reading("left", x + 1)` keeps its term shape while `x + 1` freezes
  // to a spine-let temp; x=5 so the fact reads ("left", 6).
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "predicate reading(s: Str, v: Int)\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    believe reading(\"left\", x + 1)\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena = h.ctx.arena;
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), img->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto facts = meta.beliefsOf("reading");
  ASSERT_EQ(facts.size(), 1u);
  const auto term =
      arena.linked(facts[0], h.ctx.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(term.has_value());
  const auto args = termArgValues(h.ctx.core, *term);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(arena.textOf(args[0]), "left");
  EXPECT_EQ(arena.asInt64(args[1]).value_or(-1), 6);
}

TEST(VagentExecutorTest, BelieveNestedComputedTermArgHoists) {
  // §5.2: the leaf-walk recurses Record/Term — `seen(Point{x: x + 1})`
  // keeps the Point record's marshalable shape while `x + 1` one level
  // down freezes to `_emit<N>`; x=5 so Point.x reads 6.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "record Point { x: Int }\n"
                           "predicate seen(p: Point)\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    believe seen(Point{x: x + 1})\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena = h.ctx.arena;
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), img->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto facts = meta.beliefsOf("seen");
  ASSERT_EQ(facts.size(), 1u);
  const auto term =
      arena.linked(facts[0], h.ctx.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(term.has_value());
  const auto args = termArgValues(h.ctx.core, *term);
  // vql's terms keep each argument on its own position, so the nested
  // Point record is one argument with its own x field: the computed 6.
  ASSERT_EQ(args.size(), 1u);
  EXPECT_EQ(arena.textOf(args[0]), "Point");
  const auto x = xanadu::vagent::termField(h.ctx.core, args[0], "x");
  ASSERT_TRUE(x.has_value());
  EXPECT_EQ(arena.asInt64(*x).value_or(-1), 6);
}

TEST(VagentExecutorTest, ReviseComputedTermArgHoists) {
  // §5.2: revise shares believe's ground-term tail — `revise seen(x +
  // 1)` clears the seen bank then asserts the computed fact, so x=5
  // leaves exactly seen(6) and the earlier seen(1) is gone.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "predicate seen(v: Int)\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    believe seen(1)\n"
                           "    revise seen(x + 1)\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena = h.ctx.arena;
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), img->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto facts = meta.beliefsOf("seen");
  ASSERT_EQ(facts.size(), 1u);
  const auto term =
      arena.linked(facts[0], h.ctx.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(term.has_value());
  const auto args = termArgValues(h.ctx.core, *term);
  ASSERT_EQ(args.size(), 1u);
  EXPECT_EQ(arena.asInt64(args[0]).value_or(-1), 6);
}

TEST(VagentExecutorTest, ComputedFactUnifiesAndEqualsLiteralPattern) {
  // §5.5/§3.8: `believe level(x + 1)` banks level(6) with a bits-only
  // arg cell — empty textOf. Term matching must read the scalar value,
  // not the text: a literal level(6) pattern unifies (unifyCollect)
  // and equals (beliefTermEquals) the computed fact, while level(5)
  // still refuses.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto img = h.lower("module demo\nevent Tick\n"
                           "predicate level(v: Int)\n"
                           "agent A {\n  on Tick {\n"
                           "    let x := 5\n"
                           "    believe level(x + 1)\n"
                           "  }\n}\n");
  ASSERT_TRUE(img);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto &arena = h.ctx.arena;
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), img->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto facts = meta.beliefsOf("level");
  ASSERT_EQ(facts.size(), 1u);
  const auto factHead =
      arena.linked(facts[0], h.ctx.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(factHead.has_value());

  // A ground level(N) pattern — the shape marshalPattern gives a
  // literal arg: the text and the typed Int bits together.
  const auto pattern = [&](std::string_view v) {
    xanadu::vagent::TermBuilder builder{h.ctx.core, "level"};
    builder.arg(xanadu::vagent::valueCell(
        arena, CellValue{static_cast<std::int64_t>(std::stoll(std::string{v}))}));
    return builder.build();
  };
  MetaRuntime::CaptureEnv env;
  EXPECT_TRUE(meta.matchInto(pattern("6"), *factHead, env));
  EXPECT_TRUE(meta.termMatches(pattern("6"), *factHead));
  EXPECT_FALSE(meta.matchInto(pattern("5"), *factHead, env));
  EXPECT_FALSE(meta.termMatches(pattern("5"), *factHead));
}

TEST(VagentExecutorTest, ToldFactAssertsInTheReceiversOwnTurn) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "predicate reading(s: Str, v: Int)\n"
              "agent A { on Tick { tell self reading(\"left\", 4) } }");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // `tell self` resolves the implicit to A's member name at stage
  // time; route → deliver stages the inbox record; the receiver's
  // own settle asserts the fact.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].target, "A");
  const auto deliveries = VagentExecutor::route(
      arena, h.ctx.core, h.ctx.core.home(), outbox.front());
  ASSERT_EQ(deliveries.size(), 1u);
  EXPECT_EQ(deliveries.front().kind, "tell");
  exec.deliver(arena, h.ctx.core, deliveries.front());

  ASSERT_TRUE(exec(h.execution(), h.ctx));
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto facts = meta.beliefsOf("reading");
  ASSERT_EQ(facts.size(), 1u);
  const auto grab =
      arena.linked(facts[0], h.ctx.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(grab.has_value());
  EXPECT_EQ(arena.textOf(*grab), "reading");
  const auto args = termArgs(h.ctx.core, *grab);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(arena.textOf(args[0].value), "left");
  EXPECT_EQ(arena.textOf(args[1].value), "4");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BoundAdoptAndDropTaskRoundTripTheHandle) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Start\nevent Cancel\nevent Done\n"
              "event Grant\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  var task: Opt<Intention> := none\n"
              "  on Start { task := adopt Work() }\n"
              "  on Cancel { drop task; emit Done{} }\n"
              "  plan w for Work { await Grant as g within 9s }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Turn 1 — `task := adopt` hoists: the child intention is adopted
  // AND the agent's vars record `task` holds its ref as a scalar.
  ASSERT_TRUE(exec(h.execution("Start"), h.ctx));
  const auto parked = zigzag::rankAfter(arena, image->agentCell, iDim) |
                      std::ranges::to<std::vector>();
  ASSERT_EQ(parked.size(), 1u);
  const auto taskRec =
      varsRecord(arena, h.ctx.core, image->agentCell, "task", false);
  ASSERT_TRUE(taskRec.has_value());
  const auto handle =
      arena.linked(*taskRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(handle.has_value());
  EXPECT_EQ(boundHandle(arena, *handle).value_or(-1),
            static_cast<std::int64_t>(parked.front()));

  // Turn 2 — `drop task` resolves the handle back to the record and
  // cancels it; the same spine still emits Done.
  ASSERT_TRUE(exec(h.execution("Cancel"), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, SpawnMintsTheChildAndRouteResolvesIt) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Boot\nevent Ping\nevent Pong\n"
                             "agent A {\n"
                             "  var child: Opt<Agent> := none\n"
                             "  on Boot { child := spawn A() in inner;\n"
                             "            emit Ping{} for child;\n"
                             "            emit Pong{} in inner }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena       = h.ctx.arena;
  const auto agents = h.ctx.core.findOrMintDimension("d.agents");
  const auto dirs   = h.ctx.core.findOrMintDimension("d.dirs");

  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));

  // The spawn minted a real directory member with its own $-seeds.
  CellRef dirCell = noCell;
  for (const CellRef d : zigzag::rankAfter(arena, h.ctx.core.home(), dirs))
    dirCell = d;
  ASSERT_NE(dirCell, noCell);
  // A's static image member plus the spawned instance sit on the
  // directory rank — M0 lowers one agent decl, so the spawned child
  // is a second instance of A's own declaration.
  const auto members = zigzag::rankAfter(arena, dirCell, agents) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(members.size(), 2u);
  const auto childRec =
      varsRecord(arena, h.ctx.core, image->agentCell, "child", false);
  ASSERT_TRUE(childRec.has_value());
  const auto bound =
      arena.linked(*childRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(bound.has_value());
  const auto spawned =
      static_cast<CellRef>(boundHandle(arena, *bound).value_or(-1));
  // The bound handle is the spawned member — an A-named cell that
  // isn't the running agent's own cell.
  const auto spawnedName =
      arena.linked(spawned, h.ctx.core.dims().name, DimVector::POS);
  ASSERT_TRUE(spawnedName.has_value());
  EXPECT_EQ(arena.textOf(*spawnedName), "A");
  EXPECT_NE(spawned, image->agentCell);

  // The spawn stages its wire request first — the member cell rides
  // as the payload so the drain can noteSpawnRequest and send — and
  // it is never a percept: route refuses it outright.
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 3u);
  EXPECT_EQ(outbox[0].kind, "spawn");
  EXPECT_EQ(outbox[0].payloadCell, spawned);
  EXPECT_FALSE(outbox[0].id.empty());
  EXPECT_TRUE(
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[0])
          .empty());

  // The staged emit resolves `for child` to the member's name at
  // stage time; route matches every A-named member — sender and
  // spawned child both receive the percept.
  const auto deliveries =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[1]);
  EXPECT_EQ(deliveries.size(), 2u);
  EXPECT_TRUE(std::ranges::any_of(
      deliveries, [&](const Delivery &d) { return d.agent == spawned; }));
  EXPECT_TRUE(std::ranges::all_of(
      deliveries, [](const Delivery &d) { return d.percept == "Ping"; }));

  // `in inner` broadcasts into the space: the spawned member carries
  // +d.space "inner", the declared agent carries none — only the
  // child is in scope.
  EXPECT_EQ(outbox[2].scope, "inner");
  const auto scoped =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[2]);
  ASSERT_EQ(scoped.size(), 1u);
  EXPECT_EQ(scoped.front().agent, spawned);
  EXPECT_EQ(scoped.front().percept, "Pong");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, SpawnedMemberRunsItsOwnTurnOnItsSequence) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Boot\nevent Ping\nevent Done\n"
                             "agent A {\n"
                             "  var child: Opt<Agent> := none\n"
                             "  on Boot { child := spawn A() in inner;\n"
                             "            emit Ping{} for child }\n"
                             "  on Ping { emit Done{} }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // Boot spawns the second member and emits at it; `for child`
  // resolves to the A member name so both members get the percept.
  // The spawn's wire entry leads the outbox — [1] is the Ping stage.
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].kind, "spawn");
  const auto deliveries =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[1]);
  ASSERT_EQ(deliveries.size(), 2u);
  CellRef spawned = noCell;
  for (const auto &d : deliveries) {
    exec.deliver(arena, h.ctx.core, d);
    if (d.agent != image->agentCell) spawned = d.agent;
  }
  ASSERT_NE(spawned, noCell);

  // Sequence 1 is the declared agent; sequence 2 is the spawned
  // member — each runs its own settle over its own ranks. Both
  // dispatch the shared `on Ping` clause against their own outbox.
  ASSERT_TRUE(exec(h.execution(std::nullopt, 1), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt, 2), h.ctx));
  const auto firstOut =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  const auto spawnedOut =
      VagentExecutor::drainOutbox(arena, h.ctx.core, spawned);
  // The parent's rank is spawn entry + its own Ping stage + Done;
  // the child's is only its own Done — no child minted a spawn.
  ASSERT_EQ(firstOut.size(), 3u);
  EXPECT_EQ(firstOut[2].payload, "Done");
  ASSERT_EQ(spawnedOut.size(), 1u);
  EXPECT_EQ(spawnedOut[0].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AwaitAsBindsTheFiredPerceptAgentSide) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\nevent Grant\n"
              "goal Wait() perform\n"
              "agent A {\n"
              "  on Tick { adopt Wait() }\n"
              "  plan w for Wait { await Grant as g within 9s;\n"
              "                    emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution("Grant"), h.ctx));

  // `as g` lands the fired percept's handle on the agent's vars —
  // the same cell the +d.seen journal holds.
  CellRef seen = noCell;
  for (const CellRef s : zigzag::rankAfter(
           arena, image->agentCell, h.ctx.core.findOrMintDimension("d.seen")))
    if (arena.textOf(s) == "Grant") seen = s;
  ASSERT_NE(seen, noCell);
  const auto gRec = varsRecord(arena, h.ctx.core, image->agentCell, "g", false);
  ASSERT_TRUE(gRec.has_value());
  const auto gVal =
      arena.linked(*gRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(gVal.has_value());
  EXPECT_EQ(referentOf(arena, *gVal), std::optional{seen});
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell,
                                h.ctx.core.findOrMintDimension("d.intention"))
                  .empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, DeliveredIdDeduplicatesRepeatedDelivery) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Ping\n"
                             "agent A { on Tick { emit Ping{} } }");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  const auto deliveries = VagentExecutor::route(
      arena, h.ctx.core, h.ctx.core.home(), outbox.front());
  ASSERT_EQ(deliveries.size(), 1u);

  // §3.7's at-least-once-then-detect: delivering the same entry
  // twice journals the id and skips the second staging entirely.
  exec.deliver(arena, h.ctx.core, deliveries.front());
  exec.deliver(arena, h.ctx.core, deliveries.front());
  const auto seen =
      zigzag::rankAfter(arena, image->agentCell,
                        h.ctx.core.findOrMintDimension("d.seen")) |
      std::ranges::to<std::vector>();
  const auto pending =
      zigzag::rankAfter(arena, image->agentCell,
                        h.ctx.core.findOrMintDimension("d.pending")) |
      std::ranges::to<std::vector>();
  const auto delivered =
      zigzag::rankAfter(arena, image->agentCell,
                        h.ctx.core.findOrMintDimension("d.delivered")) |
      std::ranges::to<std::vector>();
  // The journal also holds the Tick message itself — the duplicate
  // check is on the Ping entries the delivery staged.
  const auto pings = std::ranges::count_if(
      seen, [&](CellRef c) { return arena.textOf(c) == "Ping"; });
  EXPECT_EQ(pings, 1);
  EXPECT_EQ(pending.size(), 1u);
  ASSERT_EQ(delivered.size(), 1u);
  EXPECT_EQ(arena.textOf(delivered.front()), outbox.front().id);
}

TEST(VagentExecutorTest, BeliefAwaitTestsTheBankAndWakesOnTheFact) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "predicate price(item: Str, qty: Int)\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { await price(\"oil\", 4) within 9s;\n"
              "                    emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // Tick parks the intention — the price bank is empty.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto intentionDim = h.ctx.core.findOrMintDimension("d.intention");
  const auto parked = zigzag::rankAfter(arena, image->agentCell, intentionDim) |
                      std::ranges::to<std::vector>();
  ASSERT_EQ(parked.size(), 1u);

  // A price("oil", 5) fact doesn't satisfy the structural match —
  // the marshal's own tell-term minting makes the delivered cell.
  const auto tell = [&](std::string_view qty) {
    const auto term = termOf(
        h.ctx, "price",
        {arena.makeCell("oil"), arena.makeScalarCell(static_cast<std::int64_t>(
                                    std::stoll(std::string{qty})))});
    exec.deliver(arena, h.ctx.core,
                 Delivery{.agent       = image->agentCell,
                          .kind        = "tell",
                          .payloadCell = term,
                          .sender      = image->agentCell});
  };
  tell("5");
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell,
                                h.ctx.core.findOrMintDimension("d.outbox"))
                  .empty());

  // The matching fact wakes the park into the emit — receiver-side
  // belief assertion and the belief-form scan run in the same settle.
  tell("4");
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  const auto out =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out.front().payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BeliefAwaitComputedTermArgHoists) {
  // §5.2: await's term arg marshals via marshalTerm — `price("oil",
  // x + 1)` freezes `x + 1` into `_emit<N>` so the parked wait matches
  // the fact carrying 4, not the literal 5. Plan bodies run one spine
  // member per intention per execution, so the let segment and the
  // await step land on separate turns.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "predicate price(item: Str, qty: Int)\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { let x := 3\n"
              "                    await price(\"oil\", x + 1) within 9s;\n"
              "                    emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // Turn 1 — Tick adopts; the shared scalar segment runs both lets
  // (x=3, _emit0=4). Turn 2 — the await step marshals
  // price("oil", _emit0→4) and parks on the empty bank.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  const auto intentionDim = h.ctx.core.findOrMintDimension("d.intention");
  const auto parked = zigzag::rankAfter(arena, image->agentCell, intentionDim) |
                      std::ranges::to<std::vector>();
  ASSERT_EQ(parked.size(), 1u);

  const auto tell = [&](std::string_view qty) {
    xanadu::vagent::TermBuilder builder{h.ctx.core, "price"};
    builder.arg(arena.makeCell("oil"));
    builder.arg(xanadu::vagent::valueCell(
        arena,
        CellValue{static_cast<std::int64_t>(std::stoll(std::string{qty}))}));
    const auto term = builder.build();
    exec.deliver(arena, h.ctx.core,
                 Delivery{.agent       = image->agentCell,
                          .kind        = "tell",
                          .payloadCell = term,
                          .sender      = image->agentCell});
  };

  // price("oil", 5) doesn't satisfy the computed match (x + 1 = 4).
  tell("5");
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell,
                                h.ctx.core.findOrMintDimension("d.outbox"))
                  .empty());

  // The fact carrying the computed value wakes the park into the emit.
  tell("4");
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  const auto out =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out.front().payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BeliefAwaitSatisfiedImmediatelyNeverParks) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "predicate price(item: Str, qty: Int)\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  on Tick { believe price(\"oil\", 4); adopt Work() }\n"
              "  plan w for Work { await price(\"oil\", 4) within 9s;\n"
              "                    emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // The handler's believe asserts the fact; the adopted plan's await
  // step sees it in the Tick settle and advances without parking —
  // but §3.5's one-member-per-settle stepping means the emit rides
  // the next settle.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell,
                                h.ctx.core.findOrMintDimension("d.outbox"))
                  .empty());
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  const auto out =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out.front().payload, "Done");
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell,
                                h.ctx.core.findOrMintDimension("d.intention"))
                  .empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MaintainMonitorsHoldsAndFiresARestorer) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Drop\n"
              "predicate level(value: Int)\n"
              "goal Enough() maintain { holds believes level(?v) from self }\n"
              "agent A {\n"
              "  on Tick { adopt Enough() }\n"
              "  on Drop { forget level(9) }\n"
              "  plan restore for Enough { believe level(9) }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena             = h.ctx.arena;
  const auto intentionDim = h.ctx.core.findOrMintDimension("d.intention");
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto levelHolds = [&](std::string_view value) {
    return meta.believes("level",
                         termOf(h.ctx, "level",
                                {arena.makeScalarCell(static_cast<std::int64_t>(
                                    std::stoll(std::string{value})))}));
  };

  // The monitor mints on Tick; the same settle sees the empty bank
  // and fires the restorer as a delegated subgoal.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ((zigzag::rankAfter(arena, image->agentCell, intentionDim) |
             std::ranges::to<std::vector>())
                .size(),
            2u);

  // The restorer runs the plan and retires — its delegator write-
  // back readies the monitor, whose re-check now sees the fact.
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_TRUE(levelHolds("9"));

  // Only the monitor survives — the child is off the rank and no
  // new restorer fired once holds was satisfied.
  const auto live = zigzag::rankAfter(arena, image->agentCell, intentionDim) |
                    std::ranges::to<std::vector>();
  ASSERT_EQ(live.size(), 1u);

  // A lapse refires the cycle: forget removes the fact, the next
  // settle's monitor sees holds fail and fires another restorer.
  ASSERT_TRUE(exec(h.execution("Drop"), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_TRUE(levelHolds("9"));
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MaintainStaysDormantWhileHoldsIsTrue) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "predicate level(value: Int)\n"
              "goal Enough() maintain { holds believes level(?v) from self }\n"
              "agent A {\n"
              "  on Tick { believe level(9); adopt Enough() }\n"
              "  plan restore for Enough { believe level(0) }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // The fact already held at adoption — the monitor never fires the
  // restorer: one intention, no delegation, no level(0) belief.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  const auto live =
      zigzag::rankAfter(arena, image->agentCell,
                        h.ctx.core.findOrMintDimension("d.intention")) |
      std::ranges::to<std::vector>();
  ASSERT_EQ(live.size(), 1u);
  const auto subgoal = h.ctx.core.findOrMintDimension("d.subgoal");
  EXPECT_TRUE(zigzag::rankAfter(arena, live.front(), subgoal).empty());
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto levelHolds = [&](std::string_view value) {
    return meta.believes("level",
                         termOf(h.ctx, "level",
                                {arena.makeScalarCell(static_cast<std::int64_t>(
                                    std::stoll(std::string{value})))}));
  };
  EXPECT_TRUE(levelHolds("9"));
  EXPECT_FALSE(levelHolds("0"));
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MaintainHoldsConjunctsAndTheScalarHalf) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "predicate level(value: Int)\n"
              "goal Fails() maintain { holds believes level(?v) from self & "
              "3 > 4 }\n"
              "goal Passes() maintain { holds believes level(?v) from self "
              "& 3 > 2 }\n"
              "agent A {\n"
              "  on Tick { believe level(9); adopt Fails(); adopt Passes() }\n"
              "  plan fix for Fails { believe level(0) }\n"
              "  plan noop for Passes { }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena             = h.ctx.arena;
  const auto intentionDim = h.ctx.core.findOrMintDimension("d.intention");
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto levelHolds = [&](std::string_view value) {
    return meta.believes("level",
                         termOf(h.ctx, "level",
                                {arena.makeScalarCell(static_cast<std::int64_t>(
                                    std::stoll(std::string{value})))}));
  };

  // level(9) already held at adoption: Passes's `& 3 > 2` remainder
  // keeps it dormant while Fails's `& 3 > 4` fires its restorer
  // anyway — the scalar half ANDs with the belief conjunct.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ((zigzag::rankAfter(arena, image->agentCell, intentionDim) |
             std::ranges::to<std::vector>())
                .size(),
            3u);
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_TRUE(levelHolds("0"));

  // The scalar half still fails on the re-check — Fails refires on
  // the next settle rather than staying dormant.
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_EQ((zigzag::rankAfter(arena, image->agentCell, intentionDim) |
             std::ranges::to<std::vector>())
                .size(),
            3u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MaintainHoldsCapturedNamesFeedTheScalarHalf) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "predicate level(value: Int)\n"
              "goal Low() maintain { holds believes level(?v) from self & "
              "v > 5 }\n"
              "goal High() maintain { holds believes level(?v) from self "
              "& v > 10 }\n"
              "agent A {\n"
              "  on Tick { believe level(9); adopt Low(); adopt High() }\n"
              "  plan bump for High { believe level(11) }\n"
              "  plan noop for Low { }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena             = h.ctx.arena;
  const auto intentionDim = h.ctx.core.findOrMintDimension("d.intention");
  const auto count        = [&] {
    return (zigzag::rankAfter(arena, image->agentCell, intentionDim) |
            std::ranges::to<std::vector>())
        .size();
  };

  // level(9): Low's `v > 5` holds — dormant monitor. High's `v > 10`
  // rejects the same capture, so its restorer fires: two monitors
  // plus the delegated bump intention.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(count(), 3u);
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));

  // bump asserted level(11) beside level(9): the re-check unifies
  // ?v → 9, the scalar half rejects it, and the walk backtracks to
  // level(11) — `v > 10` holds on the second env and High goes
  // dormant instead of refiring forever.
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_EQ(count(), 2u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MaintainHoldsVariablesConstrainShareAndWild) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "predicate pair(a: Int, b: Int)\n"
              "predicate tag(v: Int)\n"
              "goal Same() maintain { holds believes pair(?v, ?v) from "
              "self & believes tag(?v) from self }\n"
              "goal Wild() maintain { holds believes pair(?_, ?w) from "
              "self & w == 4 }\n"
              "agent A {\n"
              "  on Tick { believe pair(3, 4); believe tag(3); "
              "adopt Same(); adopt Wild() }\n"
              "  plan fix for Same { believe pair(3, 3) }\n"
              "  plan noop for Wild { }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena             = h.ctx.arena;
  const auto intentionDim = h.ctx.core.findOrMintDimension("d.intention");
  const auto count        = [&] {
    return (zigzag::rankAfter(arena, image->agentCell, intentionDim) |
            std::ranges::to<std::vector>())
        .size();
  };

  // pair(3, 4): Same's second `?v` is a constraint, not a rebind —
  // 4 ≠ 3 fails the conjunct, so its restorer fires. Wild's `?_`
  // binds nothing, `?w` takes 4, and `w == 4` keeps Wild dormant:
  // Same's monitor and restorer plus Wild's monitor.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(count(), 3u);

  // fix asserted pair(3, 3): now `?v` binds 3 at both positions and
  // the shared env carries v = 3 into tag(?v), which tag(3)
  // satisfies — the conjunction holds on the shared capture.
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_EQ(count(), 2u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, InitialBeliefSatisfiesMaintainMonitors) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "predicate level(value: Int)\n"
              "goal Low() maintain { holds believes level(5) from self }\n"
              "agent A {\n"
              "  believe level(5)\n"
              "  on Tick { adopt Low() }\n"
              "  plan restore for Low { believe level(9) }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena             = h.ctx.arena;
  const auto intentionDim = h.ctx.core.findOrMintDimension("d.intention");
  const auto count        = [&] {
    return (zigzag::rankAfter(arena, image->agentCell, intentionDim) |
            std::ranges::to<std::vector>())
        .size();
  };

  // The member `believe level(5)` minted at image time — the maintain
  // check sees the creation fact and Low stays a dormant monitor:
  // restore's restorer never fires. Without the initial fact the
  // check would fail and the plan would spawn.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(count(), 1u);
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  EXPECT_EQ(count(), 1u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, OnInitializeFiresOnceAheadOfTheFirstPercept) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Ready\nevent Ping\n"
              "agent A {\n"
              "  on Initialize { emit Ready{} }\n"
              "  on Tick { emit Ping{} }\n"
              "}");
  ASSERT_TRUE(image);

  // Creation order lands `on Initialize` on the agent's first exec
  // turn, ahead of that turn's own percept — the outbox reads
  // [Ready, Ping], not [Ping, Ready].
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto out =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0].payload, "Ready");
  EXPECT_EQ(out[1].payload, "Ping");

  // The $initialized flag record is durable — later turns never
  // re-fire it.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  out = VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 3u);
  EXPECT_EQ(out[2].payload, "Ping");
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, GoalDroppedRaiseDispatchesTheHandlerNextTurn) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Start\nevent Cancel\nevent Done\n"
              "event Grant\nevent Down\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  var task: Opt<Intention> := none\n"
              "  on Start { task := adopt Work() }\n"
              "  on Cancel { drop task; emit Done{} }\n"
              "  on GoalDropped [occurrence.goal == \"Work\"] { emit "
              "Down{} }\n"
              "  plan w for Work { await Grant as g within 9s }\n"
              "}");
  ASSERT_TRUE(image);

  ASSERT_TRUE(exec(h.execution("Start"), h.ctx));
  // Turn 2 — `drop task` unlinks the intention and raises GoalDropped:
  // journaled now, enqueued on +d.pending so the handler dispatches
  // through the drain rather than inside the settling spine. A raise
  // during percept dispatch drains in this same turn — only raises
  // inside the intention walk wait for the next.
  ASSERT_TRUE(exec(h.execution("Cancel"), h.ctx));
  auto out =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0].payload, "Done");
  // The guard reads `goal` off the marshaled payload's named fields.
  EXPECT_EQ(out[1].payload, "Down");
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, GoalAchievedRaiseDispatchesOnRetire) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Start\nevent Won\n"
              "goal G() perform\n"
              "agent A {\n"
              "  on Start { adopt G() }\n"
              "  on GoalAchieved [occurrence.goal == \"G\"] { emit "
              "Won{} }\n"
              "  plan p for G { }\n"
              "}");
  ASSERT_TRUE(image);

  // The plan completes and the intention retires on the Start turn
  // itself; GoalAchieved's handler runs the turn after.
  ASSERT_TRUE(exec(h.execution("Start"), h.ctx));
  auto out =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  EXPECT_TRUE(out.empty());
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  out = VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].payload, "Won");
}

TEST(VagentExecutorTest, PlanFailedRaiseCarriesTheFaultCause) {
  ExecutorHarness h;
  VagentExecutor exec{[](std::string_view key) -> std::optional<std::int64_t> {
    if (key == "vagent.intention_backoff") return 0;
    return std::nullopt;
  }};
  const auto image =
      h.lower("module demo\nevent Start\nevent PF\n"
              "goal Work() perform\n"
              "goal Missing() perform\n"
              "agent A {\n"
              "  on Start { adopt Work() }\n"
              "  on PlanFailed [occurrence.cause == \"body\"] { emit "
              "PF{} }\n"
              "  plan w for Work { adopt Missing() }\n"
              "}");
  ASSERT_TRUE(image);

  // The plan body's adopt fails — the fault raises
  // PlanFailed{intention, plan, cause} and the ladder parks for
  // retry; the handler dispatches the turn after.
  ASSERT_TRUE(exec(h.execution("Start"), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  const auto out =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].payload, "PF");
}

TEST(VagentExecutorTest, GoalFailedRaisesOnceAtTheFaultCap) {
  ExecutorHarness h;
  VagentExecutor exec{[](std::string_view key) -> std::optional<std::int64_t> {
    if (key == "vagent.intention_backoff") return 0;
    if (key == "vagent.max_intention_faults") return 2;
    return std::nullopt;
  }};
  const auto image =
      h.lower("module demo\nevent Start\nevent GF\n"
              "goal Work() perform\n"
              "goal Missing() perform\n"
              "agent A {\n"
              "  on Start { adopt Work() }\n"
              "  on GoalFailed [occurrence.goal == \"Work\"] { emit "
              "GF{} }\n"
              "  plan w for Work { adopt Missing() }\n"
              "}");
  ASSERT_TRUE(image);

  // backoff 0 retries the member each settle; at the second fault the
  // goal is out of plans — GoalFailed raises once (the parked record
  // stays inspectable) and the handler fires next turn.
  ASSERT_TRUE(exec(h.execution("Start"), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  auto out =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].payload, "GF");

  // The flag record gates the raise: later settles never re-fire it.
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  out = VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agentCell);
  EXPECT_EQ(out.size(), 1u);
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, ConditionFaultRaisesOnceAcrossRefusals) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Start\nevent Grant\n"
                             "goal G() achieve { succeed when 1 > 0 }\n"
                             "agent A {\n"
                             "  on Start { adopt G() }\n"
                             "  plan p for G { await Grant as g within 9s }\n"
                             "}");
  ASSERT_TRUE(image);
  const auto seenDim = h.ctx.core.findOrMintDimension("d.seen");
  const auto journal = [&] {
    std::vector<std::string> names;
    for (const CellRef cell :
         zigzag::rankAfter(h.ctx.arena, image->agentCell, seenDim))
      names.emplace_back(h.ctx.arena.textOf(cell));
    return names;
  };

  // Turn 1: adopt parks on the await.
  ASSERT_TRUE(exec(h.execution("Start"), h.ctx));

  // Turn 2: Grant wakes the spine past its end, where the succeedTest
  // runs under a starved grant — a VmFault, not a failure — so §6.4's
  // isolation parks the intention "unchanged" and raises
  // ConditionFault once.
  auto starved                  = h.execution("Grant");
  starved.grant.maxInstructions = 1;
  ASSERT_TRUE(exec(starved, h.ctx));

  // Turn 3: still starved, the re-test refuses again — the flag gates
  // the second raise. (No `on` handler exists for either lifecycle
  // event, so the pending drain runs no fragments a starved turn
  // could fault on.)
  starved                       = h.execution(std::nullopt);
  starved.grant.maxInstructions = 1;
  ASSERT_TRUE(exec(starved, h.ctx));
  EXPECT_EQ(std::ranges::count(journal(), std::string{"ConditionFault"}), 1);

  // Turn 4: clean grant — the test produces, the intention retires.
  ASSERT_TRUE(exec(h.execution(std::nullopt), h.ctx));
  const auto names = journal();
  EXPECT_EQ(std::ranges::count(names, std::string{"ConditionFault"}), 1);
  EXPECT_EQ(std::ranges::count(names, std::string{"GoalAchieved"}), 1);
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, RecordLiteralsEmitAndFieldAccessReads) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Hit\n"
              "record Point { x: Int, y: Int }\n"
              "agent A {\n"
              "  on Tick [Point{x: 9, y: 0}.x > 5] { emit Hit{} }\n"
              "  on Tick [Point{x: 2, y: 0}.x > 5] { emit Hit{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena         = h.ctx.arena;
  const auto outboxAt = h.ctx.core.findOrMintDimension("d.outbox");
  const auto count    = [&] {
    return (zigzag::rankAfter(arena, image->agentCell, outboxAt) |
            std::ranges::to<std::vector>())
        .size();
  };
  // The record literal mints a term cell (functor + +d.name-labelled
  // +d.step fields); the guard's `.x` reads it through #FIND — the
  // first guard's 9 > 5 fires, the second's 2 > 5 fails.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(count(), 1u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, RecordArgsMarshalIntoBeliefFacts) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "record Point { x: Int, y: Int }\n"
              "predicate at(site: Point)\n"
              "goal Near() maintain { holds believes at(Point{x: ?v, "
              "y: ?w}) from self & v == 1 & w == 2 }\n"
              "goal Far() maintain { holds believes at(Point{x: ?v, "
              "y: ?w}) from self & v == 9 }\n"
              "agent A {\n"
              "  on Tick { believe at(Point{x: 1, y: 2}); "
              "adopt Near(); adopt Far() }\n"
              "  plan noop for Near { }\n"
              "  plan fix for Far { }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena             = h.ctx.arena;
  const auto intentionDim = h.ctx.core.findOrMintDimension("d.intention");
  const auto count        = [&] {
    return (zigzag::rankAfter(arena, image->agentCell, intentionDim) |
            std::ranges::to<std::vector>())
        .size();
  };
  // The record fact at(Point{x:1,y:2}) flattens to the same +d.step
  // spelling the pattern carries: ?v captures 1, ?w captures 2, and
  // Near's scalar half holds while Far's `v == 9` fires its
  // restorer — two monitors plus the delegated fix.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(count(), 3u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, PickedStreaksJournalOnStatsEachTurn) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nagent A { on Tick { } }");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  const auto statField = [&](std::string_view name) -> std::int64_t {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, "$stats", false);
    if (!rec) return -1;
    const auto cell =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!cell) return -1;
    const auto field = varsRecord(arena, h.ctx.core, *cell, name, false);
    if (!field) return -1;
    const auto v =
        arena.linked(*field, h.ctx.core.dims().values, DimVector::POS);
    return v ? arena.asInt64(*v).value_or(-1) : -1;
  };

  auto turn       = h.execution("Tick");
  turn.wakeStreak = 0;
  turn.msgStreak  = 2;
  ASSERT_TRUE(exec(turn, h.ctx));
  auto wake       = h.execution(std::nullopt);
  wake.wakeStreak = 1;
  wake.msgStreak  = 0;
  ASSERT_TRUE(exec(wake, h.ctx));

  EXPECT_EQ(statField("wakeStreak"), 1);
  EXPECT_EQ(statField("msgStreak"), 0);
  EXPECT_EQ(statField("msgs"), 1);
  EXPECT_EQ(statField("wakes"), 1);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AskElseSuppliesTheValueOnExpiry) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "question stock(item: Str): Int\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { let r := ask self.stock(\"oil\") within 1s\n"
              "                    else -1; emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Turn 1 — adopt runs the spine's ask step: the request stages and
  // the intention parks on awaitDeadline = turn+1.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  {
    const auto parked = zigzag::rankAfter(arena, image->agentCell, iDim) |
                        std::ranges::to<std::vector>();
    ASSERT_EQ(parked.size(), 1u);
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    ASSERT_TRUE(binds);
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    EXPECT_EQ(meta.intentionField(parked.front(), "awaitDeadline"), 2);
  }

  // Turn 2 — a bare wake at turn 2 meets the deadline: the else head
  // produces -1, r binds it, and the wait completes rather than
  // faulting.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r.has_value());
  const auto rv = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv.has_value());
  EXPECT_EQ(arena.asInt64(*rv).value_or(0), -1);

  // Turn 3 — the readied spine advances and emits Done.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_TRUE(std::ranges::any_of(
      outbox, [](const OutboxEntry &e) { return e.payload == "Done"; }));
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AwaitElseCompletesAnExpiredBareWait) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Grant\nevent Done\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { await Grant as g within 1s else 0;\n"
              "                    emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  // Expiry runs the else for effect: the bound name gets the produced
  // value and the plan completes — no fault lands on the record.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  {
    const auto parked = zigzag::rankAfter(arena, image->agentCell, iDim) |
                        std::ranges::to<std::vector>();
    ASSERT_EQ(parked.size(), 1u);
    auto binds =
        mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
    ASSERT_TRUE(binds);
    MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
    EXPECT_EQ(meta.intentionField(parked.front(), "faulted"), 0);
  }
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_TRUE(std::ranges::any_of(
      outbox, [](const OutboxEntry &e) { return e.payload == "Done"; }));
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AdoptArgsBindPositionallyIntoTheWhereGuard) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent High\nevent Low\n"
              "goal Work(v: Int) perform\n"
              "agent A {\n"
              "  on Tick { adopt Work(4) }\n"
              "  plan a for Work(?v) where v > 3 { emit High{} }\n"
              "  plan b for Work(?v) where v <= 3 { emit Low{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // Tick adopts Work(4): the args chain stores 4, selectClause binds
  // it positionally into each where-guard — `v > 3` selects plan a.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "High");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AdoptComputedTermArgHoists) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent High\nevent Low\n"
              "goal Work(v: Int) perform\n"
              "agent A {\n"
              "  on Tick { let x := 5; adopt Work(x + 1) }\n"
              "  plan a for Work(?v) where v > 5 { emit High{} }\n"
              "  plan b for Work(?v) where v <= 5 { emit Low{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // `x + 1` is not a marshalArg literal — the hoist freezes it into a
  // `_emit<N>` spine-let the goal arg resolves to 6, and `v > 5`
  // selects plan a.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "High");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AdoptSpineLetIdentArgResolves) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent High\nevent Low\n"
              "goal Work(v: Int) perform\n"
              "agent A {\n"
              "  on Tick { let x := 6; adopt Work(x) }\n"
              "  plan a for Work(?v) where v > 5 { emit High{} }\n"
              "  plan b for Work(?v) where v <= 5 { emit Low{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // A bare spine-let identifier needs no hoist — marshalArg's resolver
  // hands the shared value cell straight to the goal's positional arg.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "High");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AchieveComputedTermArgHoistsAcrossPlanSegments) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent High\nevent Low\n"
              "goal Outer() perform\ngoal Inner(v: Int) perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  plan o for Outer { let x := 5; achieve Inner(x + 1) }\n"
              "  plan hi for Inner(?v) where v > 5 { emit High{} }\n"
              "  plan lo for Inner(?v) where v <= 5 { emit Low{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // Plan bodies advance one spine member per intention per execution:
  // `let x`, the hoisted `_emit<N>` temp, then the achieve step each
  // take their own turn before the parent parks and the child adopts.
  // The computed arg must still bind 6 into the child's where-guard.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  for (int turn = 0; turn < 7; ++turn) ASSERT_TRUE(exec(h.execution(), h.ctx));

  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "High");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

// R4: argValuesOf judged a goal-call argument compound when it had following
// siblings on the arguments rank, which is true of every argument but the last.
// A text argument that is not last must still bind as its text.
TEST(VagentExecutorTest, AdoptBindsNonLastTextArgsAsText) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Hit\nevent Miss\n"
              "goal Work(a: Str, b: Str, c: Str) perform\n"
              "agent A {\n"
              "  on Tick { adopt Work(\"x\", \"y\", \"z\") }\n"
              "  plan p for Work(a, b, c) where a == \"x\" { emit Hit{} }\n"
              "  plan q for Work(a, b, c) where a != \"x\" { emit Miss{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Hit");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, UnlowerableBooleanConditionsRefuseNotStub) {
  ExecutorHarness h;
  // `u` is bound by nothing — the scalar remainder has no meaning
  // for it and must refuse rather than stub `true`.
  EXPECT_FALSE(
      h.lower("module demo\npredicate level(value: Int)\n"
              "goal Enough() maintain { holds believes level(?v) from self & "
              "u >= 1 }\n"
              "agent A { plan fix for Enough { believe level(9) } }"));
  // A `where` guard is the same Boolean test position — a belief
  // query there refuses instead of silently passing selection.
  EXPECT_FALSE(h.lower("module demo\nevent Tick\npredicate p(value: Int)\n"
                       "goal Work() achieve { succeed when 1 == 1 }\n"
                       "agent A { plan p for Work where believes p(?x) { } }"));
}

TEST(VagentExecutorTest, BoundAskWakesOnDeliveredAnswerAndBindsIt) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower(
      "module demo\nevent Tick\nevent Done\n"
      "question stock(item: Str): Int\n"
      "goal Outer() perform\n"
      "agent A {\n"
      "  on Tick { adopt Outer() }\n"
      "  plan o for Outer { let r := ask parent.stock(\"oil\") within 9s;\n"
      "                     emit Done{} }\n"
      "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // Turn 1 — the ask stages and parks; `let r` hoisted its result
  // name onto the step, which the park copies to awaitBind.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_EQ(
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell).size(),
      1u);

  // The adapter's answer lands through route's write half — a
  // correlated journal entry plus a pending trigger on the
  // receiver's own ranks; the correlation is the request's outbox
  // id, and the answer value rides the payload cell.
  const auto request =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "stock",
                        .payloadCell = arena.makeScalarCell(std::int64_t{7}),
                        .correlation = request.front().id});
  ASSERT_TRUE(exec(h.execution(), h.ctx));

  // The seen entry matched the parked ask, the pending entry
  // dispatched, and the bound name holds the answer's value — a
  // correlated reply binds what the receiver produced, not a handle.
  const auto rRec = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(rRec.has_value());
  const auto rVal =
      arena.linked(*rRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(rVal.has_value());
  EXPECT_EQ(arena.asInt64(*rVal).value_or(-1), 7);

  // The spine resumed into emit and the intention retired.
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[1].payload, "Done");
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell,
                                h.ctx.core.findOrMintDimension("d.intention"))
                  .empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AchieveByStagesRemotelyAndWithinBoundsTheWait) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "goal Outer() perform\n"
              "goal Inner() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  plan o for Outer { achieve Inner() by parent within 2s }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  // Turn 1 — the remote achieve stages {kind,target,payload,id} for
  // the adapter and parks the parent delegated on the within bound.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "achieve");
  EXPECT_EQ(outbox[0].target, "parent");
  EXPECT_EQ(outbox[0].payload, "Inner");
  const auto live = zigzag::rankAfter(arena, image->agentCell, iDim) |
                    std::ranges::to<std::vector>();
  ASSERT_EQ(live.size(), 1u); // the delegating parent alone — no local child
  EXPECT_EQ(meta.intentionField(live.front(), "delegated"), 1);
  EXPECT_EQ(meta.intentionField(live.front(), "awaitDeadline"), 3);

  // Turns 2–3 — the bound expires without a delivered completion:
  // the parent un-parks into the fault ladder.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(meta.intentionField(live.front(), "delegated"), 1);
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(meta.intentionField(live.front(), "delegated"), 0);
  EXPECT_EQ(meta.intentionField(live.front(), "faulted"), 1);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, RemoteAchieveAdoptsReceiverSideAndCompletes) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent ChildDone\nevent Done\n"
              "goal Deliver() perform\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  plan d for Deliver { emit ChildDone{} }\n"
              "  plan o for Outer { achieve Deliver() by self within 9s;\n"
              "                     emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Turn 1 — the remote achieve stages with `self` resolved to the
  // member name and the parent's ref riding `delegator`.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "achieve");
  EXPECT_EQ(outbox[0].target, "A");
  EXPECT_EQ(outbox[0].payload, "Deliver");
  const auto parentRef = outbox[0].delegator;
  ASSERT_NE(parentRef, noCell);

  // The adapter routes and delivers the delegation — the receiver's
  // own turn owns the adoption.
  const auto deliveries = VagentExecutor::route(
      arena, h.ctx.core, h.ctx.core.home(), outbox.front());
  ASSERT_EQ(deliveries.size(), 1u);
  exec.deliver(arena, h.ctx.core, deliveries.front());

  // Turn 2 — the inbox drain adopts Deliver as the parked parent's
  // subgoal; the child runs in the same settle, emits ChildDone and
  // retires, which readies the parent.
  ASSERT_TRUE(exec(h.execution(), h.ctx));

  // Turn 3 — the parent resumes its spine into emit Done.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto after =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(after.size(), 3u);
  EXPECT_EQ(after[1].payload, "ChildDone");
  EXPECT_EQ(after[2].payload, "Done");
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, SpawnSeedsParentLineageAndKinAcceptDelegation) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent ChildDone\nevent Done\n"
              "goal Deliver() perform\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  var child: Opt<Agent> := none\n"
              "  on Boot { child := spawn A(); adopt Outer() }\n"
              "  plan d for Deliver { emit ChildDone{} }\n"
              "  plan o for Outer { achieve Deliver() by child within 9s;\n"
              "                     emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Boot spawns the member and parks Outer on the delegation; the
  // `by child` name resolves to A, so self and the spawned member
  // both receive the achieve — and both accept it: self trivially,
  // the spawned member because §7.1's default admits the parent.
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  // The spawn's wire entry leads; [1] is the delegation's stage.
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].kind, "spawn");
  EXPECT_EQ(outbox[1].kind, "achieve");
  const auto deliveries =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[1]);
  ASSERT_EQ(deliveries.size(), 2u);
  CellRef spawned = noCell;
  for (const auto &d : deliveries) {
    exec.deliver(arena, h.ctx.core, d);
    if (d.agent != image->agentCell) spawned = d.agent;
  }
  ASSERT_NE(spawned, noCell);

  // The spawn seeded the lineage record the accepts default reads.
  const auto parent = varsRecord(arena, h.ctx.core, spawned, "$parent", false);
  ASSERT_TRUE(parent.has_value());
  const auto pv =
      arena.linked(*parent, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(pv.has_value());
  EXPECT_EQ(referentOf(arena, *pv), std::optional{image->agentCell});

  // Sequence 2 is the spawned member: its turn adopts Deliver —
  // the child runs the shared plan and finishes, which readies the
  // delegating parent on the declared agent's rank.
  ASSERT_TRUE(exec(h.execution(std::nullopt, 2), h.ctx));
  const auto spawnedOut =
      VagentExecutor::drainOutbox(arena, h.ctx.core, spawned);
  ASSERT_EQ(spawnedOut.size(), 1u);
  EXPECT_EQ(spawnedOut[0].payload, "ChildDone");
  EXPECT_TRUE(zigzag::rankAfter(arena, spawned, iDim).empty());

  // The declared agent's own delivery adopted a local child the same
  // way; its completion plus the remote child's ready the parent.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto after =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(after.size(), 4u);
  // Rank order settles the readied parent ahead of the freshly
  // adopted local child — Done before its own ChildDone; [0]/[1]
  // are the spawn and achieve stages.
  EXPECT_EQ(after[2].payload, "Done");
  EXPECT_EQ(after[3].payload, "ChildDone");
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, DelegatedAchieveRefusedByNonKinRunsTheElse) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §7.1: accepts(sender, goal_name) defaults to the lineage — a
  // declared Stranger is no kin to A, so the delegation comes back
  // `refused` through the same outbox the ask reply rides.
  const auto image = h.lower("module demo\nevent Tick\nevent Done\n"
                             "goal Work() perform\n"
                             "goal Outer() perform\n"
                             "agent A {\n"
                             "  var stranger: Opt<Agent> := none\n"
                             "  on Tick { adopt Outer() }\n"
                             "  plan w for Work { }\n"
                             "  plan o for Outer { achieve Work() by stranger "
                             "within 9s else cause;\n"
                             "                     emit Done{} }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  // M0 lowers one agent decl, so the non-kin member is a directory
  // entry the adapter would have registered — a named rank member
  // carrying no $parent lineage — and `by stranger` reaches it
  // through the bound var exactly like a spawn-result handle.
  const auto agents = h.ctx.core.findOrMintDimension("d.agents");
  const auto dirs   = h.ctx.core.findOrMintDimension("d.dirs");
  CellRef dirCell   = noCell;
  for (const CellRef d : zigzag::rankAfter(arena, h.ctx.core.home(), dirs))
    dirCell = d;
  ASSERT_NE(dirCell, noCell);
  const auto stranger = arena.makeCell();
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, dirCell, agents),
                                   agents, DimVector::POS, stranger));
  zigzag::expectWritten(arena.link(stranger, h.ctx.core.dims().name,
                                   DimVector::POS, arena.makeCell("Stranger")));
  const auto var =
      varsRecord(arena, h.ctx.core, image->agentCell, "stranger", true);
  ASSERT_TRUE(var.has_value());
  zigzag::expectWritten(
      arena.link(*var, h.ctx.core.dims().values, DimVector::POS,
                 arena.makeScalarCell(static_cast<std::int64_t>(stranger))));

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "achieve");
  const auto delegator = outbox[0].delegator;
  ASSERT_NE(delegator, noCell);
  const auto requests =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[0]);
  ASSERT_EQ(requests.size(), 1u);
  EXPECT_EQ(requests.front().agent, stranger);
  exec.deliver(arena, h.ctx.core, requests.front());

  // Stranger's turn (sequence 2 — the second declared member): the
  // accepts default admits no adoption, so instead of an intention
  // its outbox carries a `refuse` addressed to the sender's name
  // with the parked intention echoed as the delegator handle.
  ASSERT_TRUE(exec(h.execution(std::nullopt, 2), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, stranger, iDim).empty());
  const auto refusals =
      VagentExecutor::drainOutbox(arena, h.ctx.core, stranger);
  ASSERT_EQ(refusals.size(), 1u);
  EXPECT_EQ(refusals[0].kind, "refuse");
  EXPECT_EQ(refusals[0].target, "A");
  EXPECT_EQ(refusals[0].delegator, delegator);

  const auto replies =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), refusals[0]);
  ASSERT_EQ(replies.size(), 1u);
  exec.deliver(arena, h.ctx.core, replies.front());

  // The refusal marks the parked intention; its settle runs the
  // `else` with cause `refused` — recovery, not a fault — and the
  // spine resumes on the next turn like every else path.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(meta.intentionField(delegator, "faulted").value_or(0), 0);
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto after =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(after.size(), 2u);
  EXPECT_EQ(after[1].payload, "Done");
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StopTargetsOnlySelfOrSpawnedChildren) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent Tock\nevent Done\n"
              "agent A {\n"
              "  var child: Opt<Agent> := none\n"
              "  var stranger: Opt<Agent> := none\n"
              "  on Boot { child := spawn A(); stop child; emit Done{} }\n"
              "  on Tock { stop stranger }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena       = h.ctx.arena;
  const auto agents = h.ctx.core.findOrMintDimension("d.agents");
  const auto dirs   = h.ctx.core.findOrMintDimension("d.dirs");
  CellRef dirCell   = noCell;
  for (const CellRef d : zigzag::rankAfter(arena, h.ctx.core.home(), dirs))
    dirCell = d;
  ASSERT_NE(dirCell, noCell);
  const auto stranger = arena.makeCell();
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, dirCell, agents),
                                   agents, DimVector::POS, stranger));
  zigzag::expectWritten(arena.link(stranger, h.ctx.core.dims().name,
                                   DimVector::POS, arena.makeCell("Stranger")));
  const auto var =
      varsRecord(arena, h.ctx.core, image->agentCell, "stranger", true);
  ASSERT_TRUE(var.has_value());
  zigzag::expectWritten(
      arena.link(*var, h.ctx.core.dims().values, DimVector::POS,
                 arena.makeScalarCell(static_cast<std::int64_t>(stranger))));

  // `stop child` — the spawned member's $parent is the running
  // agent, so §4.5's orderly stop applies to it.
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  CellRef spawned = noCell;
  for (const CellRef dir : zigzag::rankAfter(arena, h.ctx.core.home(), dirs))
    for (const CellRef m : zigzag::rankAfter(arena, dir, agents))
      if (m != image->agentCell &&
          arena.textOf(
              *arena.linked(m, h.ctx.core.dims().name, DimVector::POS)) == "A")
        spawned = m;
  ASSERT_NE(spawned, noCell);
  const auto flag = varsRecord(arena, h.ctx.core, spawned, "destroying", false);
  ASSERT_TRUE(flag.has_value());
  EXPECT_EQ(arena
                .asInt64(*arena.linked(*flag, h.ctx.core.dims().values,
                                       DimVector::POS))
                .value_or(0),
            1);

  // `stop stranger` — no lineage either way; the host step refuses
  // and the member carries no destroy flag.
  EXPECT_FALSE(exec(h.execution("Tock"), h.ctx));
  EXPECT_FALSE(
      varsRecord(arena, h.ctx.core, stranger, "destroying", false).has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AskStagesTheQuestionAndWakesOnTheAnswer) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "question stock(item: Str): Int\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  plan o for Outer { ask parent.stock(\"oil\") within 2s;\n"
              "                     emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Turn 1 — the ask stages the {kind,target,payload,id} request and
  // parks the intention waiting on a same-named answer percept.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "ask");
  EXPECT_EQ(outbox[0].target, "parent");
  EXPECT_EQ(outbox[0].payload, "stock");
  ASSERT_EQ((zigzag::rankAfter(arena, image->agentCell, iDim) |
             std::ranges::to<std::vector>())
                .size(),
            1u);

  // Turn 2 — the adapter's answer echoes the request id as its
  // correlation; an uncorrelated same-named percept does NOT wake
  // the asker first.
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent = image->agentCell, .percept = "stock"});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  ASSERT_EQ((zigzag::rankAfter(arena, image->agentCell, iDim) |
             std::ranges::to<std::vector>())
                .size(),
            1u)
      << "uncorrelated percept must not wake the correlated ask";

  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "stock",
                        .correlation = outbox[0].id});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto after =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(after.size(), 2u);
  EXPECT_EQ(after[1].payload, "Done");
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AskComputedTermArgHoists) {
  // §5.2: ask's `peer.question(args)` payload marshals each arg via
  // marshalTerm — `stock(x + 1)` freezes `x + 1` into `_emit<N>` so the
  // staged request's payload cell carries 6 on its +d.step rank. Plan
  // bodies run one spine member per intention per execution, so the
  // temp-let segment and the ask step land on separate turns.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "question stock(v: Int): Int\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  plan o for Outer { let x := 5\n"
              "                     ask parent.stock(x + 1) within 2s }\n"
              "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  auto &arena = h.ctx.arena;
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "ask");
  EXPECT_EQ(outbox[0].payload, "stock");
  ASSERT_NE(outbox[0].payloadCell, zigzag::noCell);
  const auto args = termArgValues(h.ctx.core, outbox[0].payloadCell);
  ASSERT_EQ(args.size(), 1u);
  EXPECT_EQ(arena.asInt64(args[0]).value_or(-1), 6);
}

TEST(VagentExecutorTest, AskRunsTheReceiversAnswerAndBindsTheReply) {
  ExecutorHarness h;
  VagentExecutor exec;
  // The §7.1 round trip: the request lands in the receiver's inbox,
  // its own turn runs `answer stock` and stages the reply, and the
  // sender's wake binds the produced value to `r`.
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "question stock(item: Str): Int\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  answer stock(item: Str): Int { 42 }\n"
              "  plan o for Outer { let r := ask self.stock(\"oil\") "
              "within 9s else -1;\n"
              "                     emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  // Turn 1 — the ask stages and parks on the request id.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "ask");
  EXPECT_EQ(outbox[0].target, "A");

  // The adapter delivers the request; the receiver's own turn runs
  // the answer head and stages the correlated reply.
  const auto requests =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[0]);
  ASSERT_EQ(requests.size(), 1u);
  exec.deliver(arena, h.ctx.core, requests.front());
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[1].kind, "answer");
  EXPECT_EQ(outbox[1].percept, "stock");
  EXPECT_EQ(outbox[1].correlation, outbox[0].id);
  EXPECT_TRUE(outbox[1].fault.empty());

  const auto replies =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[1]);
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(replies[0].percept, "stock");
  EXPECT_EQ(replies[0].correlation, outbox[0].id);
  exec.deliver(arena, h.ctx.core, replies.front());

  // Turn 3 — the wake binds the answer's VALUE: `r` reads 42, not a
  // handle, and the resumed spine emits Done.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r.has_value());
  const auto rv = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv.has_value());
  EXPECT_EQ(arena.asInt64(*rv).value_or(0), 42);
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_TRUE(std::ranges::any_of(
      outbox, [](const OutboxEntry &e) { return e.payload == "Done"; }));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AskToAnUnansweredQuestionRepliesWithTheFault) {
  ExecutorHarness h;
  VagentExecutor exec;
  // No `answer ghost` exists — §7.1's receiver default replies the
  // fault `unanswered`, which runs the asker's `else` with that cause
  // rather than binding a payload.
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "question ghost(item: Str): Str\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  plan o for Outer { let r := ask self.ghost(\"x\") "
              "within 9s else cause;\n"
              "                     emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  const auto requests =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[0]);
  ASSERT_EQ(requests.size(), 1u);
  exec.deliver(arena, h.ctx.core, requests.front());
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[1].kind, "answer");
  EXPECT_EQ(outbox[1].fault, "unanswered");

  const auto replies =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[1]);
  ASSERT_EQ(replies.size(), 1u);
  exec.deliver(arena, h.ctx.core, replies.front());
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  // The else bound `r` to the cause text, and the wait completed
  // without faulting the intention — the readied spine resumes on
  // the next settle like every else recovery.
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r.has_value());
  const auto rv = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv.has_value());
  EXPECT_EQ(arena.textOf(*rv), "unanswered");
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_TRUE(std::ranges::any_of(
      outbox, [](const OutboxEntry &e) { return e.payload == "Done"; }));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AnswerOverThe32KiBBoundAnswersRemoteFault) {
  ExecutorHarness h;
  VagentExecutor exec;
  // §7.1: the answer must fit 32 KiB — the wire's ActorSend value
  // cap. A bigger inline result replies `remote_fault` rather than
  // shipping a frame the adapter must refuse anyway.
  const auto big = std::string(33 * 1024, 'x');
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "question big(): Str\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  answer big(): Str { \"" +
              big +
              "\" }\n"
              "  plan o for Outer { ask self.big() within 9s; emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  const auto requests =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[0]);
  ASSERT_EQ(requests.size(), 1u);
  exec.deliver(arena, h.ctx.core, requests.front());
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[1].kind, "answer");
  EXPECT_EQ(outbox[1].fault, "remote_fault");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AskWithAMalformedTermAnswersRemoteFault) {
  ExecutorHarness h;
  VagentExecutor exec;
  // A request whose term arity mismatches the answer head refuses
  // the fragment — the reply is the typed fault `remote_fault`, not
  // silence the asker would wait out on the deadline.
  const auto image =
      h.lower("module demo\nevent Tick\nevent Done\n"
              "question stock(item: Str): Str\n"
              "goal Outer() perform\n"
              "agent A {\n"
              "  on Tick { adopt Outer() }\n"
              "  answer stock(item: Str): Str { \"full\" }\n"
              "  plan o for Outer { let r := ask self.stock(\"oil\") "
              "within 9s else cause;\n"
              "                     emit Done{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto iDim = h.ctx.core.findOrMintDimension("d.intention");

  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  // A two-arg `stock` term: one arg over the declared arity.
  const auto bad =
      termOf(h.ctx, "stock", {arena.makeCell("a"), arena.makeCell("b")});
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .id          = outbox[0].id,
                        .kind        = "ask",
                        .payloadCell = bad,
                        .sender      = image->agentCell});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[1].kind, "answer");
  EXPECT_EQ(outbox[1].fault, "remote_fault");

  const auto replies =
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[1]);
  ASSERT_EQ(replies.size(), 1u);
  exec.deliver(arena, h.ctx.core, replies.front());
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r.has_value());
  const auto rv = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv.has_value());
  EXPECT_EQ(arena.textOf(*rv), "remote_fault");
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_TRUE(std::ranges::any_of(
      outbox, [](const OutboxEntry &e) { return e.payload == "Done"; }));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, iDim).empty());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StopSelfHaltsEveryLaterTurn) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Done\n"
                             "agent A { on Tick { stop self; emit Done{} } }");
  ASSERT_TRUE(image);
  auto &arena     = h.ctx.arena;
  const auto jDim = h.ctx.core.findOrMintDimension("d.seen");

  // Turn 1 — the spine completes: stop marks destroying and raises
  // Destroy, emit still lands (statement-boundary semantics).
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Done");
  // [Initialize, Tick, Destroy] — the orderly stop journals its
  // percept like any other.
  EXPECT_EQ((zigzag::rankAfter(arena, image->agentCell, jDim) |
             std::ranges::to<std::vector>())
                .size(),
            3u);

  // Turn 2 — a delivered Tick is neither journaled nor dispatched:
  // the destroying agent drains nothing and lands the stop.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ((zigzag::rankAfter(arena, image->agentCell, jDim) |
             std::ranges::to<std::vector>())
                .size(),
            3u);
  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "stopped", false);
  ASSERT_TRUE(rec);
  const auto flag =
      arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(flag && arena.asInt64(*flag).value_or(0) != 0);
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_EQ(outbox.size(), 1u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StopRunsOnDestroyBeforeHalting) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Bye\n"
                             "agent A {\n"
                             "  on Tick { stop self }\n"
                             "  on Destroy { emit Bye{} }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // Turn 1 — stop raises Destroy and the drain dispatches it in the
  // same turn: §4.5's "run `on Destroy`, then stop".
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Bye");

  // Later turns no-op — the stop landed once Destroy ran.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  outbox = VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_EQ(outbox.size(), 1u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

// -- §3.1/§3.8 belief store: predicate banks, provenance, the four verbs ------

TEST(VagentBeliefTest, BelieveBelievesForgetReviseRoundTrip) {
  ExecutorHarness h;
  const auto image =
      h.lower("module demo\nevent Tick\nagent A { on Tick { } }");
  ASSERT_TRUE(image);
  auto binds = mintMetaBindSet(h.ctx.arena, h.ctx.core, h.ctx.core.home(),
                               image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  auto &arena     = h.ctx.arena;
  const auto wet  = arena.makeCell("cloudy");
  const auto dry  = arena.makeCell("sunny");
  const auto peer = arena.makeCell("peer-a");

  const auto clause = meta.believe("weather", wet, peer, 7);
  ASSERT_TRUE(clause) << clause.error();
  EXPECT_TRUE(meta.believes("weather", wet));
  EXPECT_FALSE(meta.believes("weather", dry));
  EXPECT_EQ(meta.beliefsOf("weather").size(), 1u);

  // §3.1 shape: the clause sits on the bank's +d.clause rank with
  // +d.grab → term and +d.source → the {peer, turn} record.
  const auto bank = meta.beliefBank("weather");
  ASSERT_TRUE(bank.has_value());
  EXPECT_EQ(arena.textOf(*bank), "weather");
  const auto grab =
      arena.linked(*clause, h.ctx.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(grab.has_value());
  EXPECT_EQ(*grab, wet);
  const auto sourceDim = h.ctx.core.findDimension("d.source");
  ASSERT_TRUE(sourceDim.has_value());
  const auto source = arena.linked(*clause, *sourceDim, DimVector::POS);
  ASSERT_TRUE(source.has_value());
  const auto peerSlot = varsRecord(arena, h.ctx.core, *source, "peer", false);
  ASSERT_TRUE(peerSlot.has_value());
  // peer rides as scalar content — N clauses from one peer cannot
  // share the peer cell's single -d.values edge.
  const auto peerCell =
      arena.linked(*peerSlot, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(peerCell.has_value());
  EXPECT_EQ(referentOf(arena, *peerCell), std::optional{peer});
  const auto turnSlot = varsRecord(arena, h.ctx.core, *source, "turn", false);
  ASSERT_TRUE(turnSlot.has_value());
  const auto turnCell =
      arena.linked(*turnSlot, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(turnCell.has_value());
  EXPECT_EQ(arena.asInt64(*turnCell), 7);

  // forget unlinks the matching clause; revise swaps the term in one call.
  EXPECT_EQ(meta.forget("weather", wet), 1u);
  EXPECT_FALSE(meta.believes("weather", wet));
  ASSERT_TRUE(meta.believe("weather", wet, peer, 8));
  ASSERT_TRUE(meta.revise("weather", wet, dry, peer, 9));
  EXPECT_FALSE(meta.believes("weather", wet));
  EXPECT_TRUE(meta.believes("weather", dry));
  EXPECT_EQ(meta.beliefsOf("weather").size(), 1u);
}

TEST(VagentBeliefTest, PeerProvenanceSurvivesSiblingClauses) {
  ExecutorHarness h;
  const auto image =
      h.lower("module demo\nevent Tick\nagent A { on Tick { } }");
  ASSERT_TRUE(image);
  auto binds = mintMetaBindSet(h.ctx.arena, h.ctx.core, h.ctx.core.home(),
                               image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  auto &arena     = h.ctx.arena;
  const auto peer = arena.makeCell("peer-a");

  // Two clauses sourced from the same peer. A live +d.values → peer
  // edge would make them contend for the peer cell's single
  // -d.values slot — the second write silently displacing the
  // first's provenance. Scalar content keeps both.
  const auto wetClause =
      meta.believe("weather", arena.makeCell("wet"), peer, 1);
  const auto dryClause =
      meta.believe("weather", arena.makeCell("dry"), peer, 2);
  ASSERT_TRUE(wetClause && dryClause);
  const auto sourceDim = h.ctx.core.findDimension("d.source");
  ASSERT_TRUE(sourceDim.has_value());
  for (const auto *clause : {&*wetClause, &*dryClause}) {
    const auto source = arena.linked(*clause, *sourceDim, DimVector::POS);
    ASSERT_TRUE(source.has_value());
    const auto slot = varsRecord(arena, h.ctx.core, *source, "peer", false);
    ASSERT_TRUE(slot.has_value());
    const auto value =
        arena.linked(*slot, h.ctx.core.dims().values, DimVector::POS);
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(referentOf(arena, *value), std::optional{peer});
  }
}

TEST(VagentBeliefTest, CompoundTermsMatchStructurallyNotByIdentity) {
  ExecutorHarness h;
  const auto image =
      h.lower("module demo\nevent Tick\nagent A { on Tick { } }");
  ASSERT_TRUE(image);
  auto binds = mintMetaBindSet(h.ctx.arena, h.ctx.core, h.ctx.core.home(),
                               image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  auto &arena = h.ctx.arena;
  // Two distinct cells encoding the same functor tree threat(fang).
  const auto makeTerm = [&]() {
    return termOf(h.ctx, "threat", {arena.makeCell("fang")});
  };
  const auto first = makeTerm();
  const auto twin  = makeTerm();
  const auto other = termOf(h.ctx, "threat", {arena.makeCell("swarm")});
  const auto peer  = arena.makeCell("peer-a");

  ASSERT_TRUE(meta.believe("alert", first, peer, 1));
  EXPECT_TRUE(meta.believes("alert", twin));
  EXPECT_FALSE(meta.believes("alert", other));
  // Equality is order- and arity-sensitive.
  EXPECT_EQ(meta.forget("alert", other), 0u);
  EXPECT_EQ(meta.forget("alert", twin), 1u);
}

TEST(VagentBeliefTest, EvidenceEdgeLinksTheJournaledPercept) {
  ExecutorHarness h;
  const auto image =
      h.lower("module demo\nevent Tick\nagent A { on Tick { } }");
  ASSERT_TRUE(image);
  auto binds = mintMetaBindSet(h.ctx.arena, h.ctx.core, h.ctx.core.home(),
                               image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  auto &arena        = h.ctx.arena;
  const auto term    = arena.makeCell("rain");
  const auto peer    = arena.makeCell("peer-b");
  const auto percept = arena.makeCell("percept:1");

  const auto clause = meta.believe("weather", term, peer, 3, percept);
  ASSERT_TRUE(clause) << clause.error();
  const auto evidenceDim = h.ctx.core.findDimension("d.evidence");
  ASSERT_TRUE(evidenceDim.has_value());
  EXPECT_EQ(arena.linked(*clause, *evidenceDim, DimVector::POS),
            std::optional{percept});
}

TEST(VagentExecutorTest, InstallMintsTheFrameAndRunsLifecycleAndCapcall) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Installed\nevent Done\n"
              "goal Work() perform\n"
              "capacity Navigation { def goto(x: Int): Int }\n"
              "skill Walker(level: Int) implements Navigation {\n"
              "  var speed: Int := level\n"
              "  on install { emit Installed{} }\n"
              "  def goto(x: Int): Int { x * 2 }\n"
              "}\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work {\n"
              "    install Walker(5)\n"
              "    let r := Navigation.goto(21)\n"
              "    emit Done{}\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  // One spine member per settle: Tick runs install, the two wakes run
  // the capcall and the emit.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));

  // §5.3: one instance on +d.skill — +d.capacity names it a
  // Navigation, and its clone master is the frame, holding the
  // skill's name and the field the install arg seeded.
  const auto skillDim  = h.ctx.core.findOrMintDimension("d.skill");
  const auto capDim    = h.ctx.core.findOrMintDimension("d.capacity");
  const auto instances = zigzag::rankAfter(arena, image->agentCell, skillDim) |
                         std::ranges::to<std::vector>();
  ASSERT_EQ(instances.size(), 1u);
  const auto capName = arena.linked(instances.front(), capDim, DimVector::POS);
  ASSERT_TRUE(capName);
  EXPECT_EQ(arena.textOf(*capName), "Navigation");
  const auto frame =
      arena.cloneMaster(instances.front(), h.ctx.core.dims().clone);
  ASSERT_TRUE(frame);
  EXPECT_EQ(arena.textOf(*frame), "Walker");
  const auto speed = varsRecord(arena, h.ctx.core, *frame, "speed", false);
  ASSERT_TRUE(speed);
  const auto speedValue =
      arena.linked(*speed, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(speedValue);
  EXPECT_EQ(arena.asInt64(*speedValue), 5);

  // `r := Navigation.goto(21)` dispatched through the instance to
  // Walker.goto — the produced value lands on the agent's vars.
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.asInt64(*rv), 42);

  // on install's emit staged before the plan's own Done.
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].payload, "Installed");
  EXPECT_EQ(outbox[1].payload, "Done");
}

TEST(VagentExecutorTest, InstallComputedTermArgHoists) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Installed\n"
              "capacity Navigation { def goto(x: Int): Int }\n"
              "skill Walker(level: Int) implements Navigation {\n"
              "  var speed: Int := level\n"
              "  on install { emit Installed{} }\n"
              "  def goto(x: Int): Int { x * 2 }\n"
              "}\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  on Tick { let x := 5; install Walker(x + 1) }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // `x + 1` is not a marshalArg literal — the hoist freezes it into a
  // `_emit<N>` spine-let the payload arg resolves to 6; each spine
  // member takes its own settle.
  for (int turn = 0; turn < 4; ++turn)
    ASSERT_TRUE(exec(turn == 0 ? h.execution("Tick") : h.execution(), h.ctx));

  const auto skillDim  = h.ctx.core.findOrMintDimension("d.skill");
  const auto capDim    = h.ctx.core.findOrMintDimension("d.capacity");
  const auto instances = zigzag::rankAfter(arena, image->agentCell, skillDim) |
                         std::ranges::to<std::vector>();
  ASSERT_EQ(instances.size(), 1u);
  const auto capName = arena.linked(instances.front(), capDim, DimVector::POS);
  ASSERT_TRUE(capName);
  EXPECT_EQ(arena.textOf(*capName), "Navigation");
  const auto frame =
      arena.cloneMaster(instances.front(), h.ctx.core.dims().clone);
  ASSERT_TRUE(frame);
  const auto speed = varsRecord(arena, h.ctx.core, *frame, "speed", false);
  ASSERT_TRUE(speed);
  const auto speedValue =
      arena.linked(*speed, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(speedValue);
  EXPECT_EQ(arena.asInt64(*speedValue), 6);

  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Installed");
}

TEST(VagentExecutorTest, InstallEvictsASkillSharingTheCapacityWhole) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Removed\nevent Done\n"
              "goal Work() perform\n"
              "capacity Navigation { def goto(x: Int): Int }\n"
              "skill Slow implements Navigation {\n"
              "  on uninstall { emit Removed{} }\n"
              "  def goto(x: Int): Int { x }\n"
              "}\n"
              "skill Fast implements Navigation {\n"
              "  def goto(x: Int): Int { x * 2 }\n"
              "}\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work {\n"
              "    install Slow()\n"
              "    install Fast()\n"
              "    let r := Navigation.goto(21)\n"
              "    emit Done{}\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  // install / install / capcall / emit — four members, four settles.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));

  // §5.3's whole-removal: Fast shares Navigation, so Slow went
  // before Fast landed — one instance remains and it answers with
  // Fast.goto's doubling, not Slow's identity.
  const auto skillDim  = h.ctx.core.findOrMintDimension("d.skill");
  const auto instances = zigzag::rankAfter(arena, image->agentCell, skillDim) |
                         std::ranges::to<std::vector>();
  ASSERT_EQ(instances.size(), 1u);
  const auto frame =
      arena.cloneMaster(instances.front(), h.ctx.core.dims().clone);
  ASSERT_TRUE(frame);
  EXPECT_EQ(arena.textOf(*frame), "Fast");
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.asInt64(*rv), 42);
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].payload, "Removed");
  EXPECT_EQ(outbox[1].payload, "Done");
}

TEST(VagentExecutorTest, UninstallRunsTheLifecycleAndClearsTheInstances) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Installed\nevent Removed\n"
              "event Done\n"
              "goal Work() perform\n"
              "capacity Navigation { def goto(x: Int): Int }\n"
              "skill Walker implements Navigation {\n"
              "  on install { emit Installed{} }\n"
              "  on uninstall { emit Removed{} }\n"
              "  def goto(x: Int): Int { x }\n"
              "}\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work {\n"
              "    install Walker()\n"
              "    uninstall Walker\n"
              "    emit Done{}\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  // install / uninstall / emit — three members, three settles.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));

  const auto skillDim = h.ctx.core.findOrMintDimension("d.skill");
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, skillDim).empty());
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 3u);
  EXPECT_EQ(outbox[0].payload, "Installed");
  EXPECT_EQ(outbox[1].payload, "Removed");
  EXPECT_EQ(outbox[2].payload, "Done");
}

TEST(VagentExecutorTest, CapcallWithoutAnInstalledSkillRefusesTheStep) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Done\n"
                             "goal Work() perform\n"
                             "capacity Navigation { def goto(x: Int): Int }\n"
                             "agent A {\n"
                             "  uses Navigation\n"
                             "  on Tick { adopt Work() }\n"
                             "  plan w for Work {\n"
                             "    let r := Navigation.goto(21)\n"
                             "    emit Done{}\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));

  // Nothing installed provides Navigation — the step refuses, the
  // intention faults, and Done never stages.
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  EXPECT_TRUE(outbox.empty());
  const auto iDim   = h.ctx.core.findOrMintDimension("d.intention");
  const auto parked = zigzag::rankAfter(arena, image->agentCell, iDim) |
                      std::ranges::to<std::vector>();
  ASSERT_EQ(parked.size(), 1u);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds);
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  EXPECT_EQ(meta.intentionField(parked.front(), "faulted"), 1);
}

TEST(VagentExecutorTest, BehaviorMemberMountsAtCreationAndUnmounts) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Remove\nevent Counted\n"
              "behavior Reporter {\n"
              "  on Tick { emit Counted{} }\n"
              "}\n"
              "agent Host {\n"
              "  behavior Reporter\n"
              "  on Remove { unmount Reporter }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena      = h.ctx.arena;
  const auto bDim  = h.ctx.core.findOrMintDimension("d.behavior");
  const auto count = [&] {
    return VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell)
        .size();
  };

  // Turn 1 mounts the member (the $create spine) before the Tick
  // dispatches — the behavior's own clause answers it.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto instances = zigzag::rankAfter(arena, image->agentCell, bDim) |
                         std::ranges::to<std::vector>();
  ASSERT_EQ(instances.size(), 1u);
  EXPECT_EQ(arena.textOf(instances.front()), "Reporter");
  EXPECT_EQ(count(), 1u);

  // §5.7's merge runs the mounted clause on every later Tick…
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(count(), 2u);

  // …until unmount splices the instance: the next Tick contributes
  // nothing.
  ASSERT_TRUE(exec(h.execution("Remove"), h.ctx));
  EXPECT_TRUE(zigzag::rankAfter(arena, image->agentCell, bDim).empty());
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(count(), 2u);
}

TEST(VagentExecutorTest, MountedBehaviorContributesAPlanToTheGoal) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Helped\n"
                             "goal Work() perform\n"
                             "behavior Helper {\n"
                             "  plan h for Work { emit Helped{} }\n"
                             "}\n"
                             "agent A {\n"
                             "  on Tick { mount Helper() ; adopt Work() }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // mount and adopt are two spine members of the Tick clause; the
  // adopt's selectClause already merges the mounted instance's
  // per-goal table — the agent itself declares no plan for Work.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  // The adopted intention settles its plan body on the next turn.
  ASSERT_TRUE(exec(h.execution(), h.ctx));

  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Helped");
}

TEST(VagentExecutorTest, InstallMemberRunsBeforeInitialize) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Installed\nevent Init\n"
              "capacity Navigation { def goto(x: Int): Int }\n"
              "skill Walker(level: Int) implements Navigation {\n"
              "  var speed: Int := level\n"
              "  on install { emit Installed{} }\n"
              "  def goto(x: Int): Int { x }\n"
              "}\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  install Walker(7)\n"
              "  on Initialize { emit Init{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;

  // §8.5's creation order: the $create spine installs before
  // Initialize dispatches — even on a message-less first turn.
  ASSERT_TRUE(exec(h.execution(), h.ctx));

  const auto skillDim  = h.ctx.core.findOrMintDimension("d.skill");
  const auto instances = zigzag::rankAfter(arena, image->agentCell, skillDim) |
                         std::ranges::to<std::vector>();
  ASSERT_EQ(instances.size(), 1u);
  const auto frame =
      arena.cloneMaster(instances.front(), h.ctx.core.dims().clone);
  ASSERT_TRUE(frame);
  const auto speed = varsRecord(arena, h.ctx.core, *frame, "speed", false);
  ASSERT_TRUE(speed);
  const auto sv =
      arena.linked(*speed, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(sv);
  EXPECT_EQ(arena.asInt64(*sv), 7);

  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].payload, "Installed");
  EXPECT_EQ(outbox[1].payload, "Init");
}

TEST(VagentExecutorTest, UnmountOfAMissingBehaviorRefusesTheTurn) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "behavior Helper { on Tick { emit Tick{} } }\n"
                             "agent A {\n"
                             "  on Tick { unmount Helper }\n"
                             "}");
  ASSERT_TRUE(image);
  // Nothing mounted — the verb's honest no faults the turn, the same
  // contract a refused `stop` or `uninstall` keeps.
  EXPECT_FALSE(exec(h.execution("Tick"), h.ctx));
}

TEST(VagentExecutorTest, MountedBehaviorFieldsCountTicksAcrossEvents) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "behavior Counter {\n"
                             "  var ticks: Int := 0\n"
                             "  on Tick { ticks := ticks + 1 }\n"
                             "}\n"
                             "agent Host {\n"
                             "  behavior Counter\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  for (int i = 0; i < 3; ++i) ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto inst = arena.linked(
      image->agentCell, core.findOrMintDimension("d.behavior"), DimVector::POS);
  ASSERT_TRUE(inst);
  const auto ticks = varsRecord(arena, core, *inst, "ticks", false);
  ASSERT_TRUE(ticks);
  const auto value = arena.linked(*ticks, core.dims().values, DimVector::POS);
  ASSERT_TRUE(value);
  EXPECT_EQ(arena.asInt64(*value).value_or(-1), 3);
}

TEST(VagentExecutorTest, MountedBehaviorInstancesKeepSeparateFields) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "behavior Counter(start: Int) {\n"
                             "  var ticks: Int := start\n"
                             "  on Tick { ticks := ticks + 1 }\n"
                             "}\n"
                             "agent Host {\n"
                             "  behavior Counter(10)\n"
                             "  behavior Counter(100)\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  // One Tick bumped each instance through its own $owner — Counter(10)
  // reads 11, Counter(100) reads 101. Mount order is the rank's order.
  const auto bDim  = core.findOrMintDimension("d.behavior");
  const auto insts = zigzag::rankAfter(arena, image->agentCell, bDim) |
                     std::ranges::to<std::vector>();
  ASSERT_EQ(insts.size(), 2u);
  for (const auto [inst, want] : std::vector<std::pair<CellRef, int64_t>>{
           {insts[0], 11}, {insts[1], 101}}) {
    const auto ticks = varsRecord(arena, core, inst, "ticks", false);
    ASSERT_TRUE(ticks);
    const auto value = arena.linked(*ticks, core.dims().values, DimVector::POS);
    ASSERT_TRUE(value);
    EXPECT_EQ(arena.asInt64(*value).value_or(-1), want);
  }
}

TEST(VagentExecutorTest, MountComputedTermArgHoists) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "behavior Counter(start: Int) {\n"
                             "  var count: Int := start\n"
                             "}\n"
                             "agent Host {\n"
                             "  on Tick { let x := 5; mount Counter(x + 1) }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;

  // Same `_emit<N>` hoist as install — the mount payload arg resolves
  // the spine-let to 6, which seeds the instance's `count` field.
  for (int turn = 0; turn < 4; ++turn)
    ASSERT_TRUE(exec(turn == 0 ? h.execution("Tick") : h.execution(), h.ctx));

  const auto inst = arena.linked(
      image->agentCell, core.findOrMintDimension("d.behavior"), DimVector::POS);
  ASSERT_TRUE(inst);
  const auto count = varsRecord(arena, core, *inst, "count", false);
  ASSERT_TRUE(count);
  const auto value = arena.linked(*count, core.dims().values, DimVector::POS);
  ASSERT_TRUE(value);
  EXPECT_EQ(arena.asInt64(*value).value_or(-1), 6);
}

TEST(VagentExecutorTest, SkillMethodReadsAndWritesFrameFields) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Go\n"
              "capacity Navigation { def goto(x: Int): Int def probe(): Int }\n"
              "skill Walker implements Navigation {\n"
              "  var speed: Int := 0\n"
              "  on install { speed := 7 }\n"
              "  def goto(x: Int): Int { speed := x; speed }\n"
              "  def probe(): Int { speed }\n"
              "}\n"
              "agent Host {\n"
              "  uses Navigation\n"
              "  install Walker\n"
              "  on Tick { let r := Navigation.probe() }\n"
              "  on Go { let r := Navigation.goto(21) }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena  = h.ctx.arena;
  auto &core   = h.ctx.core;
  const auto r = [&]() -> std::optional<std::int64_t> {
    const auto rec = varsRecord(arena, core, image->agentCell, "r", false);
    if (!rec) return std::nullopt;
    const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
    return v ? arena.asInt64(*v) : std::nullopt;
  };
  const auto speed = [&]() -> std::optional<std::int64_t> {
    const auto inst = arena.linked(
        image->agentCell, core.findOrMintDimension("d.skill"), DimVector::POS);
    if (!inst) return std::nullopt;
    const auto frame = arena.cloneMaster(*inst, core.dims().clone);
    if (!frame) return std::nullopt;
    const auto rec = varsRecord(arena, core, *frame, "speed", false);
    if (!rec) return std::nullopt;
    const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
    return v ? arena.asInt64(*v) : std::nullopt;
  };
  // The first turn runs the creation spine — `install Walker` mounts
  // the frame and `on install`'s `speed := 7` lands before the Tick
  // dispatch — then probe reads the field through $owner.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(speed().value_or(-1), 7);
  EXPECT_EQ(r().value_or(-1), 7);
  // goto writes then reads the same field; the frame's record proves
  // the write persisted on the instance, not a frame-local copy.
  ASSERT_TRUE(exec(h.execution("Go"), h.ctx));
  EXPECT_EQ(r().value_or(-1), 21);
  EXPECT_EQ(speed().value_or(-1), 21);
}

TEST(VagentExecutorTest, MemberHeadsKeepOwnerOffTheCallerBindableChain) {
  // A skill member head declares a trailing `$owner`. Its descriptor's
  // d.fragment-param records (VAgent's full signature, which the executor
  // binds) carry it; the +d.grab chain RunCall binds does not, because a
  // RunCall callee resolves `$owner` from its caller's vars.
  ExecutorHarness h;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "capacity Navigation { def goto(x: Int): Int }\n"
                             "skill Walker implements Navigation {\n"
                             "  var speed: Int := 0\n"
                             "  def goto(x: Int): Int { speed := x; speed }\n"
                             "}\n"
                             "agent Host {\n"
                             "  uses Navigation\n"
                             "  install Walker\n"
                             "  on Tick { let r := Navigation.goto(3) }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena      = h.ctx.arena;
  const auto &dims = h.ctx.core.dims();
  const auto names = [&](std::vector<CellRef> chain) {
    std::vector<std::string> out;
    for (const auto cell : chain)
      if (const auto name = arena.linked(cell, dims.name, DimVector::POS))
        out.emplace_back(arena.textOf(*name));
    return out;
  };
  std::size_t owned = 0;
  for (const auto head : image->heads) {
    const auto descriptor = arena.linked(head, dims.values, DimVector::POS);
    if (!descriptor) continue;
    auto full = names(fragmentParameters(
        arena, fragmentRecordDims(h.ctx.core).param, *descriptor));
    std::vector<CellRef> grab;
    for (auto cell = arena.linked(*descriptor, dims.grab, DimVector::POS); cell;
         cell      = arena.linked(*cell, dims.step, DimVector::POS))
      grab.push_back(*cell);
    const auto bindable = names(grab);
    EXPECT_THAT(bindable, ::testing::Not(::testing::Contains("$owner")));
    if (!full.empty() && full.back() == "$owner") {
      ++owned;
      full.pop_back();
    }
    EXPECT_EQ(bindable, full);
  }
  EXPECT_GT(owned, 0U) << "the skill's member heads declare $owner";

  // The executor still binds the owner through the full signature.
  VagentExecutor exec;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto rec = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(rec);
  const auto value = arena.linked(*rec, dims.values, DimVector::POS);
  ASSERT_TRUE(value);
  EXPECT_EQ(arena.asInt64(*value).value_or(-1), 3);
}

TEST(VagentExecutorTest, EffectDoneResumesTheParkedIntentionWithTheResult) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\ngoal Work() perform\n"
              "capacity Navigation { effect def read(): Int within 3s }\n"
              "native skill Device implements Navigation\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  install Device\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { let r := Navigation.read() }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  // Tick adopts Work; the effect step stages the outbox entry and
  // parks the intention on the request's correlation.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(staged.size(), 1u);
  EXPECT_EQ(staged[0].kind, "effect");
  // The adapter's answer: EffectDone carrying the result, correlated
  // to the staged request — the parked wait binds it like an ask's.
  exec.deliver(arena, core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "EffectDone",
                        .payloadCell = arena.makeScalarCell(std::int64_t{42}),
                        .correlation = staged[0].id});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.asInt64(*rv).value_or(-1), 42);
}

TEST(VagentExecutorTest, EffectFailedRunsTheElseLadderWithTheCause) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\ngoal Work() perform\n"
              "capacity Navigation { effect def read(): Int within 3s }\n"
              "native skill Device implements Navigation\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  install Device\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { let r := Navigation.read() else 0 }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(staged.size(), 1u);
  // The binding's busy refusal rides the percept's fault field — the
  // wake routes it into the else ladder as `cause`.
  exec.deliver(arena, core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "EffectFailed",
                        .correlation = staged[0].id,
                        .fault       = "busy"});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.asInt64(*rv).value_or(-1), 0);
}

TEST(VagentExecutorTest, EffectDeadlineStagesCancelBeforeTheLadder) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\ngoal Work() perform\n"
              "capacity Navigation { effect def read(): Int within 1s }\n"
              "native skill Device implements Navigation\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  install Device\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { let r := Navigation.read() else 0 }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(staged.size(), 1u);
  EXPECT_EQ(staged[0].kind, "effect");
  // No delivery — the within bound elapses, staging cancel for the
  // binding before the else ladder runs.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto after = VagentExecutor::drainOutbox(arena, core, image->agentCell);
  // drainOutbox reads without consuming — the rank still holds the
  // request; the cancel is the new entry.
  ASSERT_EQ(after.size(), 2u);
  EXPECT_EQ(after[1].kind, "cancel");
  EXPECT_EQ(after[1].correlation, staged[0].id);
  const auto r = varsRecord(arena, core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.asInt64(*rv).value_or(-1), 0);
}

TEST(VagentExecutorTest, HandlerStagedEffectsFailAsAnEvent) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\nevent Seen\n"
              "capacity Navigation { effect def read(): Int within 3s }\n"
              "native skill Device implements Navigation\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  install Device\n"
              "  on Tick { Navigation.read() }\n"
              "  on EffectFailed { emit Seen{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  // The handler's bare call stages without parking — no intention
  // exists to wait, and the turn still succeeds.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(staged.size(), 1u);
  EXPECT_EQ(staged[0].kind, "effect");
  // The binding's failure arrives as the EffectFailed event the spec
  // gives handler calls — ordinary dispatch, `on EffectFailed` runs.
  exec.deliver(arena, core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "EffectFailed",
                        .correlation = staged[0].id,
                        .fault       = "busy"});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[1].kind, "emit");
  EXPECT_EQ(outbox[1].payload, "Seen");
}

TEST(VagentExecutorTest, StopChildAnnouncesChildStoppingToTheParent) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent Down\n"
              "agent A {\n"
              "  var child: Opt<Agent> := none\n"
              "  on Boot { child := spawn A(); stop child }\n"
              "  on ChildStopping [occurrence.cause == \"stop\"] { emit "
              "Down{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  // The stop lands in Boot's turn: the child is flagged destroying,
  // its own Destroy percept queues on the child, and §4.5's
  // announcement reaches the parent at once — the guarded handler
  // proves the cause field rode the percept.
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  // The spawn's wire entry leads; [1] is the handler's Down emit.
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].kind, "spawn");
  EXPECT_EQ(outbox[1].kind, "emit");
  EXPECT_EQ(outbox[1].payload, "Down");
}

TEST(VagentExecutorTest, UnroutableTargetRaisesDeliveryFailedOnTheSender) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent Note\nevent Down\n"
              "agent A {\n"
              "  var target: Opt<Agent> := none\n"
              "  on Boot { emit Note{} for target }\n"
              "  on DeliveryFailed [occurrence.kind == \"emit\"] { emit "
              "Down{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "emit");
  // No member is named "Missing" — the adapter's route comes back
  // empty, which is §7.3's failure horizon for a local send.
  EXPECT_TRUE(
      VagentExecutor::route(arena, h.ctx.core, h.ctx.core.home(), outbox[0])
          .empty());
  exec.deliveryFailed(arena, h.ctx.core, outbox[0]);
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto after =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(after.size(), 2u);
  EXPECT_EQ(after[1].payload, "Down");
  // §3.7's idempotence: a persistent outbox rank re-drains the same
  // id — the failure must not re-raise.
  exec.deliveryFailed(arena, h.ctx.core, outbox[0]);
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell).size(),
      2u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, DownOnChildRaisesChildDownAndFailsItsWaits) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent Lost\nevent Down\n"
              "question stock(item: Str): Str\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  var child: Opt<Agent> := none\n"
              "  on Boot { child := spawn A(); adopt Work() }\n"
              "  on ChildDown { emit Down{} }\n"
              "  plan w for Work { let r := ask child.stock(\"oil\") within "
              "9s else cause; emit Lost{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  // Boot spawns the member and adopts the plan; the settle runs the
  // ask step, which stages the request and parks on awaitCorr +
  // awaitPeer — the member's name is what a Down matches.
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  // The spawn's wire entry leads; [1] is the ask the plan staged.
  ASSERT_EQ(staged.size(), 2u);
  EXPECT_EQ(staged[0].kind, "spawn");
  EXPECT_EQ(staged[1].kind, "ask");
  const auto childVar =
      varsRecord(arena, core, image->agentCell, "child", false);
  ASSERT_TRUE(childVar);
  const auto childRef =
      arena.linked(*childVar, core.dims().values, DimVector::POS);
  ASSERT_TRUE(childRef);
  const auto member = boundHandle(arena, *childRef);
  ASSERT_TRUE(member);
  // The adapter's monitored-loss report: §"internal events"' Down
  // rung raises ChildDown and fails intentions waiting on the child —
  // both happen on the parent's next turn, not in the adapter's call.
  exec.childDown(arena, core, image->agentCell, static_cast<CellRef>(*member));
  // The turn's two halves: the pending drain dispatches ChildDown
  // first, then the reconsideration walk's awaitFault rung binds the
  // else's cause — the readied spine advances next turn.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(outbox.size(), 3u);
  EXPECT_EQ(outbox[2].payload, "Down");
  const auto r = varsRecord(arena, core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.textOf(*rv), "down");
  // The readied intention runs its next spine step — the plan's own
  // emit follows the else recovery, like every ask-else.
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto resumed =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(resumed.size(), 4u);
  EXPECT_EQ(resumed[3].payload, "Lost");
  // A second report for the same member is the journal's dedupe —
  // no second ChildDown dispatches.
  exec.childDown(arena, core, image->agentCell, static_cast<CellRef>(*member));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(VagentExecutor::drainOutbox(arena, core, image->agentCell).size(),
            4u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, OrderlyStopSuppressesTheTrailingActorDown) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent Note\nevent Note2\n"
              "agent A {\n"
              "  var child: Opt<Agent> := none\n"
              "  on Boot { child := spawn A(); stop child }\n"
              "  on ChildStopping { emit Note{} }\n"
              "  on ChildDown { emit Note2{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto childVar =
      varsRecord(arena, core, image->agentCell, "child", false);
  ASSERT_TRUE(childVar);
  const auto childRef =
      arena.linked(*childVar, core.dims().values, DimVector::POS);
  ASSERT_TRUE(childRef);
  const auto member = boundHandle(arena, *childRef);
  ASSERT_TRUE(member);
  // §4.5: "the parent reports one ChildStopping even when the
  // runtime's ActorDown follows it" — the stop's pre-mark makes the
  // trailing report a no-op.
  exec.childDown(arena, core, image->agentCell, static_cast<CellRef>(*member));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  // [0] is the spawn's wire entry; the stop's Note is the only emit.
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].kind, "spawn");
  EXPECT_EQ(outbox[1].payload, "Note");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, OrderlyStopFailsWaitsParkedOnTheChild) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent Go\nevent Note\nevent Lost\n"
              "question stock(item: Str): Str\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  var child: Opt<Agent> := none\n"
              "  on Boot { child := spawn A(); adopt Work() }\n"
              "  on Go { stop child }\n"
              "  on ChildStopping { emit Note{} }\n"
              "  plan w for Work { let r := ask child.stock(\"oil\") within "
              "9s else cause; emit Lost{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  // The spawn's wire entry leads; [1] is the ask the plan parked on.
  ASSERT_EQ(staged.size(), 2u);
  EXPECT_EQ(staged[0].kind, "spawn");
  EXPECT_EQ(staged[1].kind, "ask");
  // §"child loss": ChildStopping fails the waits the same way a
  // down would — before this mark the orderly path left a parked
  // ask waiting forever, because the trailing ActorDown's ChildDown
  // is the very report the stop pre-marks away.
  ASSERT_TRUE(exec(h.execution("Go"), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.textOf(*rv), "stop");
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(outbox.size(), 4u);
  EXPECT_EQ(outbox[2].payload, "Note");
  EXPECT_EQ(outbox[3].payload, "Lost");
  // The shared dedupe: an adapter-side report for the same member —
  // a terminate racing the orderly stop — raises no second
  // ChildStopping, and the trailing ActorDown stays suppressed.
  const auto childVar =
      varsRecord(arena, core, image->agentCell, "child", false);
  ASSERT_TRUE(childVar);
  const auto member = boundHandle(
      arena, *arena.linked(*childVar, core.dims().values, DimVector::POS));
  ASSERT_TRUE(member);
  exec.childStopping(arena, core, image->agentCell,
                     static_cast<CellRef>(*member), "terminate");
  exec.childDown(arena, core, image->agentCell, static_cast<CellRef>(*member));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(VagentExecutor::drainOutbox(arena, core, image->agentCell).size(),
            4u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, AdapterSideStopCauseRaisesChildStoppingAndFailsWaits) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent Note\nevent Lost\n"
              "question stock(item: Str): Str\n"
              "goal Work() perform\n"
              "agent A {\n"
              "  var child: Opt<Agent> := none\n"
              "  on Boot { child := spawn A(); adopt Work() }\n"
              "  on ChildStopping [occurrence.cause == \"lease\"] { emit "
              "Note{} }\n"
              "  plan w for Work { let r := ask child.stock(\"oil\") within "
              "9s else cause; emit Lost{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(staged.size(), 2u);
  const auto childVar =
      varsRecord(arena, core, image->agentCell, "child", false);
  ASSERT_TRUE(childVar);
  const auto member = boundHandle(
      arena, *arena.linked(*childVar, core.dims().values, DimVector::POS));
  ASSERT_TRUE(member);
  // §4.5's adapter-side half: a lapsed lease is an orderly stop the
  // executor cannot see — the adapter stages the same envelope the
  // `stop` verb writes: Destroy for the member's own settle,
  // ChildStopping{child, cause} for the parent, "lease" into the
  // else cause of every wait on the member.
  exec.childStopping(arena, core, image->agentCell,
                     static_cast<CellRef>(*member), "lease");
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.textOf(*rv), "lease");
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(outbox.size(), 4u);
  EXPECT_EQ(outbox[2].payload, "Note");
  EXPECT_EQ(outbox[3].payload, "Lost");
  // One report per member: the lease observer redelivering (or the
  // ActorDown it precedes) raises nothing new.
  exec.childStopping(arena, core, image->agentCell,
                     static_cast<CellRef>(*member), "lease");
  exec.childDown(arena, core, image->agentCell, static_cast<CellRef>(*member));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(VagentExecutor::drainOutbox(arena, core, image->agentCell).size(),
            4u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest,
     RefusedSpawnFailsStagedDeliveriesAndRaisesSpawnFailed) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Boot\nevent Note\nevent "
              "Refused\nevent Lost\n"
              "agent A {\n"
              "  var child: Opt<Agent> := none\n"
              "  on Boot { child := spawn A(); emit Note{} for child }\n"
              "  on SpawnFailed { emit Refused{} }\n"
              "  on DeliveryFailed [occurrence.cause == "
              "\"spawn_refused\"] { emit Lost{} }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  // The spawn's wire entry leads; [1] is the emit staged to the
  // member's name — the refusal fails exactly that entry.
  ASSERT_EQ(staged.size(), 2u);
  EXPECT_EQ(staged[0].kind, "spawn");
  EXPECT_EQ(staged[1].kind, "emit");
  const auto childVar =
      varsRecord(arena, core, image->agentCell, "child", false);
  ASSERT_TRUE(childVar);
  const auto childRef =
      arena.linked(*childVar, core.dims().values, DimVector::POS);
  ASSERT_TRUE(childRef);
  const auto member = boundHandle(arena, *childRef);
  ASSERT_TRUE(member);
  // §8.6: the refusal raises SpawnFailed and fails the deliveries
  // staged to the member's name — the staged emit was never
  // deliverable after the refusal.
  exec.spawnFailed(arena, core, image->agentCell,
                   static_cast<CellRef>(*member));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(outbox.size(), 4u);
  EXPECT_EQ(outbox[2].payload, "Lost");
  EXPECT_EQ(outbox[3].payload, "Refused");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, MovedRebindsStalePeerRefsAndRaisesMoved) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Boot\nevent Note\n"
                             "agent A {\n"
                             "  var child: Opt<Agent> := none\n"
                             "  on Boot { child := spawn A() }\n"
                             "  on Moved { emit Note{} }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  const auto childVar =
      varsRecord(arena, core, image->agentCell, "child", false);
  ASSERT_TRUE(childVar);
  const auto childRef =
      arena.linked(*childVar, core.dims().values, DimVector::POS);
  ASSERT_TRUE(childRef);
  const auto oldMember = boundHandle(arena, *childRef);
  ASSERT_TRUE(oldMember);
  const auto name = arena.linked(static_cast<CellRef>(*oldMember),
                                 core.dims().name, DimVector::POS);
  ASSERT_TRUE(name);
  // The adapter's new reference record for the same peer name — a
  // migration's pid change minted it; the receiver's $peers update is
  // a rebind, not a name rewrite.
  const auto moved = arena.makeCell();
  zigzag::expectWritten(arena.link(moved, core.dims().name, DimVector::POS,
                                   arena.makeCell(arena.textOf(*name))));
  exec.moved(arena, core, image->agentCell, moved);
  const auto after =
      arena.linked(*childVar, core.dims().values, DimVector::POS);
  ASSERT_TRUE(after);
  EXPECT_EQ(referentOf(arena, *after), std::optional{moved});
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  // [0] is the spawn's wire entry; Moved's Note is the only emit.
  ASSERT_EQ(outbox.size(), 2u);
  EXPECT_EQ(outbox[0].kind, "spawn");
  EXPECT_EQ(outbox[1].payload, "Note");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, ResumedFailsEffectWaitsWithMigrated) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\ngoal Work() perform\n"
              "capacity Navigation { effect def read(): Str within 9s }\n"
              "native skill Device implements Navigation\n"
              "agent A {\n"
              "  uses Navigation\n"
              "  install Device\n"
              "  on Tick { adopt Work() }\n"
              "  plan w for Work { let r := Navigation.read() else cause }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  auto &core  = h.ctx.core;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto staged =
      VagentExecutor::drainOutbox(arena, core, image->agentCell);
  ASSERT_EQ(staged.size(), 1u);
  EXPECT_EQ(staged[0].kind, "effect");
  // §5.4: a resumed agent cannot follow its in-flight effects — the
  // else ladder's cause is "migrated", which the test reads off r.
  exec.resumed(arena, core, image->agentCell);
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto r = varsRecord(arena, core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto rv = arena.linked(*r, core.dims().values, DimVector::POS);
  ASSERT_TRUE(rv);
  EXPECT_EQ(arena.textOf(*rv), "migrated");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BehaviorGoalMemberAdoptsTheBehaviorsPlan) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Done\n"
                             "behavior Sweeper {\n"
                             "  goal Sweep() perform\n"
                             "  plan s for Sweep { emit Done{} }\n"
                             "}\n"
                             "agent A {\n"
                             "  behavior Sweeper()\n"
                             "  on Tick { adopt Sweep() }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  // The behavior's goal member declares the shared symbol; adopt
  // resolves it and §5.7's merge finds the plan on the mounted
  // instance's own bank.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  ASSERT_TRUE(exec(h.execution(), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "emit");
  EXPECT_EQ(outbox[0].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BeliefAssertRunsThePlusTriggerWithItsCapture) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "predicate pos(v: Int)\n"
                             "agent A {\n"
                             "  var r : Int := 0\n"
                             "  on +pos(?v) { r := v }\n"
                             "  on Tick { believe pos(41) }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  // believe stages the pend; the same turn's drain fires the handler.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto v = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(v);
  EXPECT_EQ(arena.asInt64(*v).value_or(0), 41);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BeliefRetractRunsTheMinusTrigger) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "predicate pos(v: Int)\n"
                             "agent A {\n"
                             "  var r : Int := 0\n"
                             "  on -pos(?v) { r := v }\n"
                             "  on +pos(?v) { r := 0 - v }\n"
                             "  on Tick { believe pos(7); forget pos(7) }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  // The assert's "+pos" handler writes -7 first; the retract's
  // "-pos" handler overwrites with the bound value — both stages
  // land on one drain, in order.
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto r = varsRecord(arena, h.ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(r);
  const auto v = arena.linked(*r, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(v);
  EXPECT_EQ(arena.asInt64(*v).value_or(0), 7);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

// V1e: `on -p` fires once for each live belief that leaves the live rank, by
// whichever verb moved it, at the moment it moves; the history rank never
// fires anything, and a forget that matches nothing fires nothing.
TEST(VagentExecutorTest, RetractTriggerFiresOncePerRetiredBelief) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "predicate pos(v: Int)\n"
                             "agent A {\n"
                             "  var gone : Int := 0\n"
                             "  var came : Int := 0\n"
                             "  on -pos(?v) { gone := gone + 1 }\n"
                             "  on +pos(?v) { came := came + 1 }\n"
                             "  on Tick { believe pos(7); revise pos(8); "
                             "revise pos(9); forget pos(1) }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto field = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return std::int64_t{-1};
    const auto v = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return v ? arena.asInt64(*v).value_or(-1) : -1;
  };
  EXPECT_EQ(field("came"), 3) << "three beliefs were asserted";
  EXPECT_EQ(field("gone"), 2)
      << "two left the live rank; the forget of an absent fact fired nothing";

  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  EXPECT_EQ(meta.beliefsOf("pos").size(), 1u);
  const auto history = meta.beliefHistoryOf("pos");
  ASSERT_EQ(history.size(), 2u);
  EXPECT_TRUE(meta.retractedAt(history.front()).has_value())
      << "the host verbs pass the turn they ran on";
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BeliefPatternUnifiesNestedAndRepeatedAndWildcard) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image =
      h.lower("module demo\nevent Tick\n"
              "record Pair { a: Int, b: Int }\n"
              "predicate edge(p: Pair)\n"
              "predicate eq(x: Int, y: Int)\n"
              "predicate any(x: Int, y: Int)\n"
              "agent A {\n"
              "  var a : Int := 0\n"
              "  var b : Int := 0\n"
              "  var w : Int := 0\n"
              "  on +edge(Pair{a: ?x, b: ?y}) { a := x + y }\n"
              "  on +eq(?x, ?x) { b := x }\n"
              "  on +any(?_, ?v) { w := v }\n"
              "  on Tick { believe edge(Pair{a: 3, b: 4}); "
              "believe eq(9, 9); believe eq(1, 2); believe any(6, 8) }\n"
              "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto field = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return std::int64_t{-1};
    const auto v = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return v ? arena.asInt64(*v).value_or(-1) : -1;
  };
  // Nested term: both captures bind — 3 + 4.
  EXPECT_EQ(field("a"), 7);
  // Repeated `?x` constrains: eq(9, 9) fires, eq(1, 2) never matches.
  EXPECT_EQ(field("b"), 9);
  // `?_` is a pure wildcard — only the second capture binds.
  EXPECT_EQ(field("w"), 8);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BeliefTriggerGuardReadsTheCapturedVariable) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\nevent Done\n"
                             "predicate val(v: Int)\n"
                             "agent A {\n"
                             "  on +val(?v) [v > 10] { emit Done{} }\n"
                             "  on Tick { believe val(5); believe val(15) }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  // val(5) unifies but the guard refuses it — only val(15) emits.
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].payload, "Done");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, BehaviorBeliefHandlerBindsItsOwnInstance) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\n"
                             "predicate mark(v: Int)\n"
                             "behavior Watch {\n"
                             "  var count : Int := 0\n"
                             "  on +mark(?v) { count := count + v }\n"
                             "}\n"
                             "agent A {\n"
                             "  var hits : Int := 0\n"
                             "  behavior Watch()\n"
                             "  on +mark(?v) { hits := hits + 1 }\n"
                             "  on Tick { believe mark(3); believe mark(4) }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  // §5.7's merge on the belief arm: the agent's own handler and the
  // mounted instance's both staged, in table order. The instance's
  // count accumulated 3 + 4 under its own $owner — not the agent's.
  const auto hits =
      varsRecord(arena, h.ctx.core, image->agentCell, "hits", false);
  ASSERT_TRUE(hits);
  const auto hv = arena.linked(*hits, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(hv);
  EXPECT_EQ(arena.asInt64(*hv).value_or(-1), 2);
  const auto behaviorDim = h.ctx.core.findOrMintDimension("d.behavior");
  const auto insts       = std::ranges::to<std::vector>(
      zigzag::rankAfter(arena, image->agentCell, behaviorDim));
  ASSERT_EQ(insts.size(), 1u);
  // An instance field's vars record holds the dual-linked holder —
  // the int rides the holder's own scalar bits.
  const auto count =
      varsRecord(arena, h.ctx.core, insts.front(), "count", false);
  ASSERT_TRUE(count);
  const auto cv =
      arena.linked(*count, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(cv);
  EXPECT_EQ(arena.asInt64(*cv).value_or(-1), 7);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, P12StringAndIntBuiltinsExecuteInTurn) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "event Tick\n"
                             "agent A {\n"
                             "  var len: Int := 0\n"
                             "  var sub: Str := \"\"\n"
                             "  var s: Str := \"\"\n"
                             "  on Tick {\n"
                             "    len := str_len(\"hello world\")\n"
                             "    sub := str_slice(\"hello world\", 0, 5)\n"
                             "    s := int_to_str(42)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  auto &arena = h.ctx.arena;
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));

  const auto lenRec =
      varsRecord(arena, h.ctx.core, image->agentCell, "len", false);
  ASSERT_TRUE(lenRec);
  const auto lenVal =
      arena.linked(*lenRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(lenVal);
  EXPECT_EQ(arena.asInt64(*lenVal).value_or(-1), 11);

  const auto subRec =
      varsRecord(arena, h.ctx.core, image->agentCell, "sub", false);
  ASSERT_TRUE(subRec);
  const auto subVal =
      arena.linked(*subRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(subVal);
  EXPECT_EQ(arena.textOf(*subVal), "hello");

  const auto sRec = varsRecord(arena, h.ctx.core, image->agentCell, "s", false);
  ASSERT_TRUE(sRec);
  const auto sVal =
      arena.linked(*sRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(sVal);
  EXPECT_EQ(arena.textOf(*sVal), "42");
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // Compiler-level execution of byte_at and str_to_int
  Compiler compiler{h.ctx.core, h.ctx.vm};
  auto parsedByte = Parser("byte_at(\"hello\", 1)").parseExpression();
  ASSERT_TRUE(parsedByte.has_value());
  auto compiledByte = compiler.compileStatement(**parsedByte);
  ASSERT_TRUE(compiledByte.has_value());
  const auto cursor1 = h.ctx.vm.spawnCursor(compiledByte->entry);
  h.ctx.vm.setCursorOpcode(cursor1, compiledByte->entry);
  const auto res1 = h.ctx.vm.run(cursor1);
  EXPECT_TRUE(res1.success);
  EXPECT_EQ(arena.asInt64(compiledByte->result).value_or(-1),
            static_cast<std::int64_t>('e'));

  auto parsedInt = Parser("str_to_int(\"420\")").parseExpression();
  ASSERT_TRUE(parsedInt.has_value());
  auto compiledInt = compiler.compileStatement(**parsedInt);
  ASSERT_TRUE(compiledInt.has_value());
  const auto cursor2 = h.ctx.vm.spawnCursor(compiledInt->entry);
  h.ctx.vm.setCursorOpcode(cursor2, compiledInt->entry);
  const auto res2 = h.ctx.vm.run(cursor2);
  EXPECT_TRUE(res2.success);
  EXPECT_EQ(arena.asInt64(compiledInt->result).value_or(-1), 420);
}

TEST(VagentExecutorTest, P13MakeCellAndHeadOfExecuteInTurn) {
  ExecutorHarness h;
  auto &arena = h.ctx.arena;
  Compiler compiler{h.ctx.core, h.ctx.vm};

  auto parsedCell = Parser("make_cell(42)").parseExpression();
  ASSERT_TRUE(parsedCell.has_value());
  auto compiledCell = compiler.compileStatement(**parsedCell);
  ASSERT_TRUE(compiledCell.has_value());
  const auto cursor = h.ctx.vm.spawnCursor(compiledCell->entry);
  h.ctx.vm.setCursorOpcode(cursor, compiledCell->entry);
  const auto res = h.ctx.vm.run(cursor);
  EXPECT_TRUE(res.success);
  const auto mintedCell =
      namedCell(arena, compiledCell->result).value_or(zigzag::noCell);
  EXPECT_NE(mintedCell, zigzag::noCell);
  EXPECT_EQ(arena.asInt64(mintedCell).value_or(-1), 42);

  // Turn execution with make_cell and head_of
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Tick\n"
                             "agent A {\n"
                             "  var n: Int := 0\n"
                             "  on Tick {\n"
                             "    let c := make_cell(77)\n"
                             "    let h := head_of(code\"77\")\n"
                             "    n := 77\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  const auto nRec = varsRecord(arena, h.ctx.core, image->agentCell, "n", false);
  ASSERT_TRUE(nRec);
  const auto nVal =
      arena.linked(*nRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(nVal);
  EXPECT_EQ(arena.asInt64(*nVal).value_or(-1), 77);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaCellStructureVerbsReadAndWriteDims) {
  ExecutorHarness h;
  auto &arena = h.ctx.arena;
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), arena.makeCell());
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const auto a = arena.makeCell("alpha");
  const auto b = arena.makeCell("beta");
  const auto c = arena.makeCell("gamma");
  const auto d = arena.makeCell("delta");

  // set_link writes the first Posward link on a named dim; link_of reads
  // it back — the pair a .vagent pass uses for the R1 schema's +d.name.
  EXPECT_TRUE(meta.setLink(a, "d.name", b));
  EXPECT_EQ(meta.linkOf(a, "d.name"), std::optional<CellRef>{b});
  EXPECT_EQ(arena.linked(a, h.ctx.core.dims().name, DimVector::POS),
            std::optional<CellRef>{b});

  // set_link overwrites the existing link rather than ranking a second.
  EXPECT_TRUE(meta.setLink(a, "d.name", c));
  EXPECT_EQ(meta.linkOf(a, "d.name"), std::optional<CellRef>{c});

  // An unknown dimension name refuses both directions.
  EXPECT_FALSE(meta.setLink(a, "d.no.such.dim", b));
  EXPECT_FALSE(meta.linkOf(a, "d.no.such.dim").has_value());

  // append_link grows a dim rank; links_of enumerates its members in
  // walk order — the vars-record enumeration shape.
  EXPECT_TRUE(meta.appendLink(a, "d.step", b));
  EXPECT_TRUE(meta.appendLink(a, "d.step", c));
  EXPECT_TRUE(meta.appendLink(a, "d.step", d));
  const auto members = meta.linksOf(a, "d.step");
  EXPECT_THAT(members, ::testing::UnorderedElementsAre(b, c, d));

  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaCellStructureVerbsLowerFromVagentSource) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var ok_set: Bool := false\n"
                             "  var ok_app: Bool := false\n"
                             "  var ok_done: Bool := false\n"
                             "  on Probe {\n"
                             "    let a := make_cell(\"alpha\")\n"
                             "    let b := make_cell(\"beta\")\n"
                             "    let c := make_cell(\"gamma\")\n"
                             "    ok_set := set_link(a, \"d.name\", b)\n"
                             "    let nm := link_of(a, \"d.name\")\n"
                             "    let ls := links_of(a, \"d.step\")\n"
                             "    ok_app := append_link(a, \"d.step\", c)\n"
                             "    ok_done := true\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  // set_link/append_link report true; link_of found the d.name link and
  // links_of a (possibly empty) List — both engaged, so `!= none` holds.
  for (const auto &v : {std::pair{"ok_set", true}, std::pair{"ok_app", true},
                        std::pair{"ok_done", true}}) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, v.first, false);
    ASSERT_TRUE(rec) << v.first;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    ASSERT_TRUE(val);
    EXPECT_EQ(arena.asBool(*val).value_or(false), v.second) << v.first;
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaOpAuthoringVerbsLowerFromVagentSource) {
  // mint_op/op_bind_in/op_bind_out — the opcode-graph primitives an
  // in-language emitter needs: .vagent code mints real opcode cells
  // (registered in the VM's opcodeMap_, the only channel that names
  // kinds above the content-decodable ceiling), wires operands through
  // the OpHandle slot protocol, and spin-links with ordinary set_link.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var add_op: Opt<Cell> := none\n"
                             "  var scan_op: Opt<Cell> := none\n"
                             "  var bad_op: Opt<Cell> := none\n"
                             "  var in_a: Bool := false\n"
                             "  var in_b: Bool := false\n"
                             "  var out_c: Bool := false\n"
                             "  var spin_ok: Bool := false\n"
                             "  on Probe {\n"
                             "    let add_opt := mint_op(\"Add\")\n"
                             "    let scr_opt := mint_op(\"ScanPush\")\n"
                             "    add_op := add_opt\n"
                             "    scan_op := scr_opt\n"
                             "    bad_op := mint_op(\"NoSuchKind\")\n"
                             "    let add := add_opt ?? agent_cell()\n"
                             "    let scr := scr_opt ?? agent_cell()\n"
                             "    let a := make_cell(20)\n"
                             "    let b := make_cell(22)\n"
                             "    let c := make_cell(0)\n"
                             "    in_a := op_bind_in(add, a)\n"
                             "    in_b := op_bind_in(add, b)\n"
                             "    out_c := op_bind_out(add, c)\n"
                             "    spin_ok := set_link(add, \"d.spin\", scr)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };

  const CellRef addOp  = readCellVar("add_op");
  const CellRef scanOp = readCellVar("scan_op");
  const CellRef badOp  = readCellVar("bad_op");
  ASSERT_NE(addOp, noCell);
  ASSERT_NE(scanOp, noCell);
  // An unknown ABI label mints nothing — the Opt stays the canonical
  // noneCell sentinel rather than erroring the whole clause.
  EXPECT_EQ(badOp, h.ctx.core.noneCell());
  EXPECT_TRUE(readBoolVar("in_a"));
  EXPECT_TRUE(readBoolVar("in_b"));
  EXPECT_TRUE(readBoolVar("out_c"));
  EXPECT_TRUE(readBoolVar("spin_ok"));

  // The minted cells are real registered opcodes — ScanPush sits above
  // the content-decodable ceiling, so getOpcodeKind answering it at
  // all proves mintOpcode's opcodeMap_ registration reached this VM.
  EXPECT_EQ(h.ctx.vm.getOpcodeKind(addOp),
            std::optional<OpcodeKind>{OpcodeKind::Add});
  EXPECT_EQ(h.ctx.vm.getOpcodeKind(scanOp),
            std::optional<OpcodeKind>{OpcodeKind::ScanPush});

  // op_bind_in/out wired the OpHandle slots: inputsOf/outputsOf resolve
  // them back to the operand cells (20, 22 in; the 0-valued target out).
  const auto inputs = h.ctx.core.inputsOf(addOp);
  ASSERT_EQ(inputs.size(), 2u);
  EXPECT_EQ(arena.asInt64(inputs[0]).value_or(-1), 20);
  EXPECT_EQ(arena.asInt64(inputs[1]).value_or(-1), 22);
  const auto outputs = h.ctx.core.outputsOf(addOp);
  ASSERT_EQ(outputs.size(), 1u);
  EXPECT_EQ(arena.asInt64(outputs[0]).value_or(-1), 0);

  // set_link("d.spin") is the ordinary Posward edge the emitter's
  // opChain uses — no dedicated spin verb needed.
  EXPECT_EQ(arena.linked(addOp, h.ctx.core.dims().spin, DimVector::POS),
            std::optional<CellRef>{scanOp});
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitConstFragmentFromVagent) {
  // The fragment.cpp residual's first in-language slice: an `on` clause
  // emits a complete runnable fragment — the Value/Return epilogue ops,
  // the spec cell's +d.vars fields, the +d.refs body-cell wing, then
  // build_fragment/validate/register — with no C++ spec interpreter.
  // `def f(){42}`'s shape: result_slot is the Int64 literal, entry is
  // the Value op, produced_slot the flag cell; bodyCells order mirrors
  // materialize.cpp's track() sequence including bind re-tracks.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var head_opt: Opt<Cell> := none\n"
                             "  var spec_ok: Bool := false\n"
                             "  var valid_ok: Bool := false\n"
                             "  on Probe {\n"
                             // result literal + epilogue operand cells
                             "    let lit := make_cell(42)\n"
                             "    let prod := make_cell(false)\n"
                             "    let zero := make_cell(0)\n"
                             "    let mone := make_cell(-1)\n"
                             "    let tv := make_cell(true)\n"
                             "    let tsucc := make_cell(0)\n"
                             // ops: Value first (entry), Return second
                             "    let vopt := mint_op(\"Value\")\n"
                             "    let vop := vopt ?? agent_cell()\n"
                             "    let ropt := mint_op(\"Return\")\n"
                             "    let rop := ropt ?? agent_cell()\n"
                             "    op_bind_in(vop, prod)\n"
                             "    op_bind_in(vop, zero)\n"
                             "    op_bind_in(vop, mone)\n"
                             "    op_bind_in(vop, tv)\n"
                             "    op_bind_out(vop, tsucc)\n"
                             "    set_link(vop, \"d.spin\", rop)\n"
                             // spec: text label + boxed +d.vars fields
                             "    let spec := make_cell(\"frag_const\")\n"
                             "    let eb := make_cell(vop)\n"
                             "    let rb := make_cell(lit)\n"
                             "    let pb := make_cell(prod)\n"
                             "    let tb := make_cell(\"Int\")\n"
                             "    let ub := make_cell(1)\n"
                             "    let cb := make_cell(1)\n"
                             "    set_var(spec, \"entry\", eb)\n"
                             "    set_var(spec, \"result_slot\", rb)\n"
                             "    set_var(spec, \"produced_slot\", pb)\n"
                             "    set_var(spec, \"result_type\", tb)\n"
                             "    set_var(spec, \"pure\", ub)\n"
                             "    spec_ok := set_var(spec, \"closed\", cb)\n"
                             // +d.refs wing: Int64-boxed bodyCells chained
                             // by d.step, C++ track() order with the
                             // bindIn/bindOut re-tracks included.
                             "    let r0 := make_cell(lit)\n"
                             "    set_link(spec, \"d.refs\", r0)\n"
                             "    let r1 := make_cell(prod)\n"
                             "    set_link(r0, \"d.step\", r1)\n"
                             "    let r2 := make_cell(zero)\n"
                             "    set_link(r1, \"d.step\", r2)\n"
                             "    let r3 := make_cell(mone)\n"
                             "    set_link(r2, \"d.step\", r3)\n"
                             "    let r4 := make_cell(tv)\n"
                             "    set_link(r3, \"d.step\", r4)\n"
                             "    let r5 := make_cell(tsucc)\n"
                             "    set_link(r4, \"d.step\", r5)\n"
                             "    let r6 := make_cell(vop)\n"
                             "    set_link(r5, \"d.step\", r6)\n"
                             "    let r7 := make_cell(prod)\n"
                             "    set_link(r6, \"d.step\", r7)\n"
                             "    let r8 := make_cell(zero)\n"
                             "    set_link(r7, \"d.step\", r8)\n"
                             "    let r9 := make_cell(mone)\n"
                             "    set_link(r8, \"d.step\", r9)\n"
                             "    let r10 := make_cell(tv)\n"
                             "    set_link(r9, \"d.step\", r10)\n"
                             "    let r11 := make_cell(tsucc)\n"
                             "    set_link(r10, \"d.step\", r11)\n"
                             "    let r12 := make_cell(rop)\n"
                             "    set_link(r11, \"d.step\", r12)\n"
                             // the host-verbed tail: build → validate →
                             // register, head surfaced through head_opt.
                             "    let hopt := build_fragment(spec)\n"
                             "    head_opt := hopt\n"
                             "    let head := hopt ?? agent_cell()\n"
                             "    valid_ok := validate(head)\n"
                             "    register(head)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };

  EXPECT_TRUE(readBoolVar("spec_ok"));
  const CellRef head = readOptCellVar("head_opt");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  EXPECT_TRUE(readBoolVar("valid_ok"));

  // The emitted head is a real fragment: run it and expect the literal.
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto outcome = meta.runFragment(head, {});
  ASSERT_EQ(outcome.refusal, MetaRunOutcome::Refusal::None) << outcome.detail;
  ASSERT_TRUE(outcome.produced);
  ASSERT_TRUE(outcome.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*outcome.result), 42);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitBinaryFragmentFromVagent) {
  // The same in-language emission, one level deeper: `def f(){20 + 22}`
  // mints a real Add op between the literals and the epilogue — entry
  // is the Add (opChain.front()), result_slot its output cell, and the
  // spin chain runs add→Value→Return. bodyCells order mirrors
  // emitBinary's track() sequence: operands, dst slot, op, then the
  // bindIn/bindOut re-tracks.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var head_opt: Opt<Cell> := none\n"
                             "  var spec_ok: Bool := false\n"
                             "  var valid_ok: Bool := false\n"
                             "  on Probe {\n"
                             // body: two literals, dst slot, Add op
                             "    let lita := make_cell(20)\n"
                             "    let litb := make_cell(22)\n"
                             "    let dst := make_cell(0)\n"
                             "    let aopt := mint_op(\"Add\")\n"
                             "    let aop := aopt ?? agent_cell()\n"
                             "    op_bind_in(aop, lita)\n"
                             "    op_bind_in(aop, litb)\n"
                             "    op_bind_out(aop, dst)\n"
                             // epilogue operand cells + ops
                             "    let prod := make_cell(false)\n"
                             "    let zero := make_cell(0)\n"
                             "    let mone := make_cell(-1)\n"
                             "    let tv := make_cell(true)\n"
                             "    let tsucc := make_cell(0)\n"
                             "    let vopt := mint_op(\"Value\")\n"
                             "    let vop := vopt ?? agent_cell()\n"
                             "    let ropt := mint_op(\"Return\")\n"
                             "    let rop := ropt ?? agent_cell()\n"
                             "    op_bind_in(vop, prod)\n"
                             "    op_bind_in(vop, zero)\n"
                             "    op_bind_in(vop, mone)\n"
                             "    op_bind_in(vop, tv)\n"
                             "    op_bind_out(vop, tsucc)\n"
                             // spin chain: add → Value → Return
                             "    set_link(aop, \"d.spin\", vop)\n"
                             "    set_link(vop, \"d.spin\", rop)\n"
                             // spec: entry=addOp, result_slot=dst
                             "    let spec := make_cell(\"frag_add\")\n"
                             "    let eb := make_cell(aop)\n"
                             "    let rb := make_cell(dst)\n"
                             "    let pb := make_cell(prod)\n"
                             "    let tb := make_cell(\"Int\")\n"
                             "    let ub := make_cell(1)\n"
                             "    let cb := make_cell(1)\n"
                             "    set_var(spec, \"entry\", eb)\n"
                             "    set_var(spec, \"result_slot\", rb)\n"
                             "    set_var(spec, \"produced_slot\", pb)\n"
                             "    set_var(spec, \"result_type\", tb)\n"
                             "    set_var(spec, \"pure\", ub)\n"
                             "    spec_ok := set_var(spec, \"closed\", cb)\n"
                             // +d.refs wing — emitBinary + epilogue
                             // track() order with bind re-tracks.
                             "    let r0 := make_cell(lita)\n"
                             "    set_link(spec, \"d.refs\", r0)\n"
                             "    let r1 := make_cell(litb)\n"
                             "    set_link(r0, \"d.step\", r1)\n"
                             "    let r2 := make_cell(dst)\n"
                             "    set_link(r1, \"d.step\", r2)\n"
                             "    let r3 := make_cell(aop)\n"
                             "    set_link(r2, \"d.step\", r3)\n"
                             "    let r4 := make_cell(lita)\n"
                             "    set_link(r3, \"d.step\", r4)\n"
                             "    let r5 := make_cell(litb)\n"
                             "    set_link(r4, \"d.step\", r5)\n"
                             "    let r6 := make_cell(dst)\n"
                             "    set_link(r5, \"d.step\", r6)\n"
                             "    let r7 := make_cell(prod)\n"
                             "    set_link(r6, \"d.step\", r7)\n"
                             "    let r8 := make_cell(zero)\n"
                             "    set_link(r7, \"d.step\", r8)\n"
                             "    let r9 := make_cell(mone)\n"
                             "    set_link(r8, \"d.step\", r9)\n"
                             "    let r10 := make_cell(tv)\n"
                             "    set_link(r9, \"d.step\", r10)\n"
                             "    let r11 := make_cell(tsucc)\n"
                             "    set_link(r10, \"d.step\", r11)\n"
                             "    let r12 := make_cell(vop)\n"
                             "    set_link(r11, \"d.step\", r12)\n"
                             "    let r13 := make_cell(prod)\n"
                             "    set_link(r12, \"d.step\", r13)\n"
                             "    let r14 := make_cell(zero)\n"
                             "    set_link(r13, \"d.step\", r14)\n"
                             "    let r15 := make_cell(mone)\n"
                             "    set_link(r14, \"d.step\", r15)\n"
                             "    let r16 := make_cell(tv)\n"
                             "    set_link(r15, \"d.step\", r16)\n"
                             "    let r17 := make_cell(tsucc)\n"
                             "    set_link(r16, \"d.step\", r17)\n"
                             "    let r18 := make_cell(rop)\n"
                             "    set_link(r17, \"d.step\", r18)\n"
                             "    let hopt := build_fragment(spec)\n"
                             "    head_opt := hopt\n"
                             "    let head := hopt ?? agent_cell()\n"
                             "    valid_ok := validate(head)\n"
                             "    register(head)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };

  EXPECT_TRUE(readBoolVar("spec_ok"));
  const CellRef head = readOptCellVar("head_opt");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  EXPECT_TRUE(readBoolVar("valid_ok"));

  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto outcome = meta.runFragment(head, {});
  ASSERT_EQ(outcome.refusal, MetaRunOutcome::Refusal::None) << outcome.detail;
  ASSERT_TRUE(outcome.produced);
  ASSERT_TRUE(outcome.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*outcome.result), 42);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitParamFragmentFromVagent) {
  // Parameters: `def f(x: Int): Int { x + 1 }`. Each param mints a
  // Resolve op (name cell in, slot cell out) ahead of the body ops —
  // entry is the Resolve (opChain.front()) — and the spec's +d.grab
  // chain declares (name, type) so buildFragmentFromSpec derives arity
  // and the descriptor's parameter records. runFragment(head, {41})
  // must bind x=41 through Resolve into the Add's left input.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var head_opt: Opt<Cell> := none\n"
                             "  var spec_ok: Bool := false\n"
                             "  var valid_ok: Bool := false\n"
                             "  on Probe {\n"
                             // param x: name cell, slot cell, Resolve op
                             "    let xname := make_cell(\"x\")\n"
                             "    let xslot := make_cell(0)\n"
                             "    let xopt := mint_op(\"Resolve\")\n"
                             "    let xop := xopt ?? agent_cell()\n"
                             "    op_bind_in(xop, xname)\n"
                             "    op_bind_out(xop, xslot)\n"
                             // body x + 1 — x resolves to xslot untracked
                             "    let litb := make_cell(1)\n"
                             "    let dst := make_cell(0)\n"
                             "    let aopt := mint_op(\"Add\")\n"
                             "    let aop := aopt ?? agent_cell()\n"
                             "    op_bind_in(aop, xslot)\n"
                             "    op_bind_in(aop, litb)\n"
                             "    op_bind_out(aop, dst)\n"
                             // epilogue operand cells + ops
                             "    let prod := make_cell(false)\n"
                             "    let zero := make_cell(0)\n"
                             "    let mone := make_cell(-1)\n"
                             "    let tv := make_cell(true)\n"
                             "    let tsucc := make_cell(0)\n"
                             "    let vopt := mint_op(\"Value\")\n"
                             "    let vop := vopt ?? agent_cell()\n"
                             "    let ropt := mint_op(\"Return\")\n"
                             "    let rop := ropt ?? agent_cell()\n"
                             "    op_bind_in(vop, prod)\n"
                             "    op_bind_in(vop, zero)\n"
                             "    op_bind_in(vop, mone)\n"
                             "    op_bind_in(vop, tv)\n"
                             "    op_bind_out(vop, tsucc)\n"
                             // spin chain: resolve → add → Value → Return
                             "    set_link(xop, \"d.spin\", aop)\n"
                             "    set_link(aop, \"d.spin\", vop)\n"
                             "    set_link(vop, \"d.spin\", rop)\n"
                             // spec: entry=Resolve, result_slot=dst
                             "    let spec := make_cell(\"frag_param\")\n"
                             "    let eb := make_cell(xop)\n"
                             "    let rb := make_cell(dst)\n"
                             "    let pb := make_cell(prod)\n"
                             "    let tb := make_cell(\"Int\")\n"
                             "    let ub := make_cell(1)\n"
                             "    let cb := make_cell(1)\n"
                             "    set_var(spec, \"entry\", eb)\n"
                             "    set_var(spec, \"result_slot\", rb)\n"
                             "    set_var(spec, \"produced_slot\", pb)\n"
                             "    set_var(spec, \"result_type\", tb)\n"
                             "    set_var(spec, \"pure\", ub)\n"
                             "    spec_ok := set_var(spec, \"closed\", cb)\n"
                             // spec param wing: text=name cell,
                             // +d.values→type text, spec.+d.grab→it
                             "    let pc := make_cell(\"x\")\n"
                             "    let pt := make_cell(\"Int\")\n"
                             "    set_link(pc, \"d.values\", pt)\n"
                             "    set_link(spec, \"d.grab\", pc)\n"
                             // +d.refs wing — param/body/epilogue
                             // track() order with bind re-tracks.
                             "    let r0 := make_cell(xname)\n"
                             "    set_link(spec, \"d.refs\", r0)\n"
                             "    let r1 := make_cell(xslot)\n"
                             "    set_link(r0, \"d.step\", r1)\n"
                             "    let r2 := make_cell(xop)\n"
                             "    set_link(r1, \"d.step\", r2)\n"
                             "    let r3 := make_cell(xname)\n"
                             "    set_link(r2, \"d.step\", r3)\n"
                             "    let r4 := make_cell(xslot)\n"
                             "    set_link(r3, \"d.step\", r4)\n"
                             "    let r5 := make_cell(litb)\n"
                             "    set_link(r4, \"d.step\", r5)\n"
                             "    let r6 := make_cell(dst)\n"
                             "    set_link(r5, \"d.step\", r6)\n"
                             "    let r7 := make_cell(aop)\n"
                             "    set_link(r6, \"d.step\", r7)\n"
                             "    let r8 := make_cell(xslot)\n"
                             "    set_link(r7, \"d.step\", r8)\n"
                             "    let r9 := make_cell(litb)\n"
                             "    set_link(r8, \"d.step\", r9)\n"
                             "    let r10 := make_cell(dst)\n"
                             "    set_link(r9, \"d.step\", r10)\n"
                             "    let r11 := make_cell(prod)\n"
                             "    set_link(r10, \"d.step\", r11)\n"
                             "    let r12 := make_cell(zero)\n"
                             "    set_link(r11, \"d.step\", r12)\n"
                             "    let r13 := make_cell(mone)\n"
                             "    set_link(r12, \"d.step\", r13)\n"
                             "    let r14 := make_cell(tv)\n"
                             "    set_link(r13, \"d.step\", r14)\n"
                             "    let r15 := make_cell(tsucc)\n"
                             "    set_link(r14, \"d.step\", r15)\n"
                             "    let r16 := make_cell(vop)\n"
                             "    set_link(r15, \"d.step\", r16)\n"
                             "    let r17 := make_cell(prod)\n"
                             "    set_link(r16, \"d.step\", r17)\n"
                             "    let r18 := make_cell(zero)\n"
                             "    set_link(r17, \"d.step\", r18)\n"
                             "    let r19 := make_cell(mone)\n"
                             "    set_link(r18, \"d.step\", r19)\n"
                             "    let r20 := make_cell(tv)\n"
                             "    set_link(r19, \"d.step\", r20)\n"
                             "    let r21 := make_cell(tsucc)\n"
                             "    set_link(r20, \"d.step\", r21)\n"
                             "    let r22 := make_cell(rop)\n"
                             "    set_link(r21, \"d.step\", r22)\n"
                             "    let hopt := build_fragment(spec)\n"
                             "    head_opt := hopt\n"
                             "    let head := hopt ?? agent_cell()\n"
                             "    valid_ok := validate(head)\n"
                             "    register(head)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };

  EXPECT_TRUE(readBoolVar("spec_ok"));
  const CellRef head = readOptCellVar("head_opt");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  EXPECT_TRUE(readBoolVar("valid_ok"));

  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto outcome = meta.runFragment(head, {std::int64_t{41}});
  ASSERT_EQ(outcome.refusal, MetaRunOutcome::Refusal::None) << outcome.detail;
  ASSERT_TRUE(outcome.produced);
  ASSERT_TRUE(outcome.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*outcome.result), 42);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitConstViaVagentDef) {
  // The same const-fragment emission, but authored as a `def` method —
  // the shape real emitter.vagent helpers take. Meta verbs make the body
  // +d.step spine content, so `emit_const()` in the clause lowers to a
  // member:call the executor runSpine's; the Opt<Cell> tail binds back
  // through the value-position result channel. This is the invocation
  // path AST-driven emitter defs will use until runSpine is public.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var head_opt: Opt<Cell> := none\n"
                             "  var valid_ok: Bool := false\n"
                             "\n"
                             "  def emit_const(): Opt<Cell> {\n"
                             // result literal + epilogue operand cells
                             "    let lit := make_cell(42)\n"
                             "    let prod := make_cell(false)\n"
                             "    let zero := make_cell(0)\n"
                             "    let mone := make_cell(-1)\n"
                             "    let tv := make_cell(true)\n"
                             "    let tsucc := make_cell(0)\n"
                             // ops: Value first (entry), Return second
                             "    let vopt := mint_op(\"Value\")\n"
                             "    let vop := vopt ?? agent_cell()\n"
                             "    let ropt := mint_op(\"Return\")\n"
                             "    let rop := ropt ?? agent_cell()\n"
                             "    op_bind_in(vop, prod)\n"
                             "    op_bind_in(vop, zero)\n"
                             "    op_bind_in(vop, mone)\n"
                             "    op_bind_in(vop, tv)\n"
                             "    op_bind_out(vop, tsucc)\n"
                             "    set_link(vop, \"d.spin\", rop)\n"
                             // spec + boxed +d.vars fields
                             "    let spec := make_cell(\"frag_const_def\")\n"
                             "    let eb := make_cell(vop)\n"
                             "    let rb := make_cell(lit)\n"
                             "    let pb := make_cell(prod)\n"
                             "    let tb := make_cell(\"Int\")\n"
                             "    let ub := make_cell(1)\n"
                             "    let cb := make_cell(1)\n"
                             "    set_var(spec, \"entry\", eb)\n"
                             "    set_var(spec, \"result_slot\", rb)\n"
                             "    set_var(spec, \"produced_slot\", pb)\n"
                             "    set_var(spec, \"result_type\", tb)\n"
                             "    set_var(spec, \"pure\", ub)\n"
                             "    set_var(spec, \"closed\", cb)\n"
                             // +d.refs wing — track() order incl. re-tracks
                             "    let r0 := make_cell(lit)\n"
                             "    set_link(spec, \"d.refs\", r0)\n"
                             "    let r1 := make_cell(prod)\n"
                             "    set_link(r0, \"d.step\", r1)\n"
                             "    let r2 := make_cell(zero)\n"
                             "    set_link(r1, \"d.step\", r2)\n"
                             "    let r3 := make_cell(mone)\n"
                             "    set_link(r2, \"d.step\", r3)\n"
                             "    let r4 := make_cell(tv)\n"
                             "    set_link(r3, \"d.step\", r4)\n"
                             "    let r5 := make_cell(tsucc)\n"
                             "    set_link(r4, \"d.step\", r5)\n"
                             "    let r6 := make_cell(vop)\n"
                             "    set_link(r5, \"d.step\", r6)\n"
                             "    let r7 := make_cell(prod)\n"
                             "    set_link(r6, \"d.step\", r7)\n"
                             "    let r8 := make_cell(zero)\n"
                             "    set_link(r7, \"d.step\", r8)\n"
                             "    let r9 := make_cell(mone)\n"
                             "    set_link(r8, \"d.step\", r9)\n"
                             "    let r10 := make_cell(tv)\n"
                             "    set_link(r9, \"d.step\", r10)\n"
                             "    let r11 := make_cell(tsucc)\n"
                             "    set_link(r10, \"d.step\", r11)\n"
                             "    let r12 := make_cell(rop)\n"
                             "    set_link(r11, \"d.step\", r12)\n"
                             // build → validate → register straight-line;
                             // head_opt is written def-side since the
                             // member:call tail only carries the last
                             // scalar segment's value.
                             "    let hopt := build_fragment(spec)\n"
                             "    head_opt := hopt\n"
                             "    let h := hopt!\n"
                             "    valid_ok := validate(h)\n"
                             "    register(h)\n"
                             "    hopt\n"
                             "  }\n"
                             "\n"
                             "  on Probe {\n"
                             "    emit_const()\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };

  EXPECT_TRUE(readBoolVar("valid_ok"));
  const CellRef head = readOptCellVar("head_opt");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());

  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  const auto outcome = meta.runFragment(head, {});
  ASSERT_EQ(outcome.refusal, MetaRunOutcome::Refusal::None) << outcome.detail;
  ASSERT_TRUE(outcome.produced);
  ASSERT_TRUE(outcome.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*outcome.result), 42);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaEmitCoalesceFragmentFromVagent) {
  // Host-call ops: `def f(x: Opt<Int>): Int { x ?? 7 }`. `??` lowers to
  // a Nop whose `#`-dispatch label is cell text — mint_op("Nop") plus
  // zz.set_text(nop, "#OPT_COALESCE") labels it with no new ABI, then
  // the usual OpHandle binds. runFragment with a real arg yields it;
  // with the noneCell sentinel it yields the fallback 7.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var head_opt: Opt<Cell> := none\n"
                             "  var spec_ok: Bool := false\n"
                             "  var valid_ok: Bool := false\n"
                             "  on Probe {\n"
                             // param x: name cell, slot cell, Resolve op
                             "    let xname := make_cell(\"x\")\n"
                             "    let xslot := make_cell(0)\n"
                             "    let xopt := mint_op(\"Resolve\")\n"
                             "    let xop := xopt ?? agent_cell()\n"
                             "    op_bind_in(xop, xname)\n"
                             "    op_bind_out(xop, xslot)\n"
                             // body x ?? 7 — opt=xslot, fall=lit7,
                             // labeled #OPT_COALESCE Nop, out=dst
                             "    let lit7 := make_cell(7)\n"
                             "    let dst := make_cell(0)\n"
                             "    let nopt := mint_op(\"Nop\")\n"
                             "    let nop := nopt ?? agent_cell()\n"
                             "    zz.set_text(nop, \"#OPT_COALESCE\")\n"
                             "    op_bind_in(nop, xslot)\n"
                             "    op_bind_in(nop, lit7)\n"
                             "    op_bind_out(nop, dst)\n"
                             // epilogue operand cells + ops
                             "    let prod := make_cell(false)\n"
                             "    let zero := make_cell(0)\n"
                             "    let mone := make_cell(-1)\n"
                             "    let tv := make_cell(true)\n"
                             "    let tsucc := make_cell(0)\n"
                             "    let vopt := mint_op(\"Value\")\n"
                             "    let vop := vopt ?? agent_cell()\n"
                             "    let ropt := mint_op(\"Return\")\n"
                             "    let rop := ropt ?? agent_cell()\n"
                             "    op_bind_in(vop, prod)\n"
                             "    op_bind_in(vop, zero)\n"
                             "    op_bind_in(vop, mone)\n"
                             "    op_bind_in(vop, tv)\n"
                             "    op_bind_out(vop, tsucc)\n"
                             // spin chain: resolve → coalesce → Value → Return
                             "    set_link(xop, \"d.spin\", nop)\n"
                             "    set_link(nop, \"d.spin\", vop)\n"
                             "    set_link(vop, \"d.spin\", rop)\n"
                             // spec: entry=Resolve, result_slot=dst
                             "    let spec := make_cell(\"frag_coalesce\")\n"
                             "    let eb := make_cell(xop)\n"
                             "    let rb := make_cell(dst)\n"
                             "    let pb := make_cell(prod)\n"
                             "    let tb := make_cell(\"Int\")\n"
                             "    let ub := make_cell(1)\n"
                             "    let cb := make_cell(1)\n"
                             "    set_var(spec, \"entry\", eb)\n"
                             "    set_var(spec, \"result_slot\", rb)\n"
                             "    set_var(spec, \"produced_slot\", pb)\n"
                             "    set_var(spec, \"result_type\", tb)\n"
                             "    set_var(spec, \"pure\", ub)\n"
                             "    spec_ok := set_var(spec, \"closed\", cb)\n"
                             // spec param wing: x : Opt<Int>
                             "    let pc := make_cell(\"x\")\n"
                             "    let pt := make_cell(\"Opt<Int>\")\n"
                             "    set_link(pc, \"d.values\", pt)\n"
                             "    set_link(spec, \"d.grab\", pc)\n"
                             // +d.refs wing — param/body/epilogue
                             // track() order with bind re-tracks.
                             "    let r0 := make_cell(xname)\n"
                             "    set_link(spec, \"d.refs\", r0)\n"
                             "    let r1 := make_cell(xslot)\n"
                             "    set_link(r0, \"d.step\", r1)\n"
                             "    let r2 := make_cell(xop)\n"
                             "    set_link(r1, \"d.step\", r2)\n"
                             "    let r3 := make_cell(xname)\n"
                             "    set_link(r2, \"d.step\", r3)\n"
                             "    let r4 := make_cell(xslot)\n"
                             "    set_link(r3, \"d.step\", r4)\n"
                             "    let r5 := make_cell(lit7)\n"
                             "    set_link(r4, \"d.step\", r5)\n"
                             "    let r6 := make_cell(dst)\n"
                             "    set_link(r5, \"d.step\", r6)\n"
                             "    let r7 := make_cell(nop)\n"
                             "    set_link(r6, \"d.step\", r7)\n"
                             "    let r8 := make_cell(xslot)\n"
                             "    set_link(r7, \"d.step\", r8)\n"
                             "    let r9 := make_cell(lit7)\n"
                             "    set_link(r8, \"d.step\", r9)\n"
                             "    let r10 := make_cell(dst)\n"
                             "    set_link(r9, \"d.step\", r10)\n"
                             "    let r11 := make_cell(prod)\n"
                             "    set_link(r10, \"d.step\", r11)\n"
                             "    let r12 := make_cell(zero)\n"
                             "    set_link(r11, \"d.step\", r12)\n"
                             "    let r13 := make_cell(mone)\n"
                             "    set_link(r12, \"d.step\", r13)\n"
                             "    let r14 := make_cell(tv)\n"
                             "    set_link(r13, \"d.step\", r14)\n"
                             "    let r15 := make_cell(tsucc)\n"
                             "    set_link(r14, \"d.step\", r15)\n"
                             "    let r16 := make_cell(vop)\n"
                             "    set_link(r15, \"d.step\", r16)\n"
                             "    let r17 := make_cell(prod)\n"
                             "    set_link(r16, \"d.step\", r17)\n"
                             "    let r18 := make_cell(zero)\n"
                             "    set_link(r17, \"d.step\", r18)\n"
                             "    let r19 := make_cell(mone)\n"
                             "    set_link(r18, \"d.step\", r19)\n"
                             "    let r20 := make_cell(tv)\n"
                             "    set_link(r19, \"d.step\", r20)\n"
                             "    let r21 := make_cell(tsucc)\n"
                             "    set_link(r20, \"d.step\", r21)\n"
                             "    let r22 := make_cell(rop)\n"
                             "    set_link(r21, \"d.step\", r22)\n"
                             "    let hopt := build_fragment(spec)\n"
                             "    head_opt := hopt\n"
                             "    let head := hopt ?? agent_cell()\n"
                             "    valid_ok := validate(head)\n"
                             "    register(head)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readOptCellVar = [&](std::string_view name) -> CellRef {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return noCell;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    if (!val) return noCell;
    // A cell value is a typed reference to its cell.
    if (const auto ref = arena.handleTarget(*val)) return *ref;
    const auto pos = arena.asInt64(*val);
    return pos ? static_cast<CellRef>(*pos) : noCell;
  };
  const auto readBoolVar = [&](std::string_view name) {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return false;
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.asBool(*val).value_or(false) : false;
  };

  EXPECT_TRUE(readBoolVar("spec_ok"));
  const CellRef head = readOptCellVar("head_opt");
  ASSERT_NE(head, noCell);
  ASSERT_NE(head, h.ctx.core.noneCell());
  EXPECT_TRUE(readBoolVar("valid_ok"));

  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  // A real value flows through ?? unchanged; the noneCell sentinel
  // takes the fallback arm.
  const auto some = meta.runFragment(head, {std::int64_t{5}});
  ASSERT_EQ(some.refusal, MetaRunOutcome::Refusal::None) << some.detail;
  ASSERT_TRUE(some.produced);
  ASSERT_TRUE(some.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*some.result), 5);

  const auto none = meta.runFragment(
      head, {CellValue{static_cast<std::int64_t>(h.ctx.core.noneCell())}});
  ASSERT_EQ(none.refusal, MetaRunOutcome::Refusal::None) << none.detail;
  ASSERT_TRUE(none.produced);
  ASSERT_TRUE(none.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*none.result), 7);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, ZigzagOpsExecuteInAgentClause) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var outtext: Str := \"\"\n"
                             "  on Probe {\n"
                             "    outtext := zz.text_of(zz.make_cell(\"hi\"))\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;
  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "outtext", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), "hi");
}

TEST(VagentExecutorTest, MetaCellResultReadsViaZigzag) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var a: Cell := agent_cell()\n"
                             "  var outtext: Str := \"\"\n"
                             "  on Probe {\n"
                             "    a := make_cell(\"alpha\")\n"
                             "    outtext := zz.text_of(a)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;
  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "outtext", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), "alpha");
}

TEST(VagentExecutorTest, StdMetaOptionalReadsCoalesce) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var node: Cell := agent_cell()\n"
                             "  var plus: Cell := agent_cell()\n"
                             "  var ty: Cell := agent_cell()\n"
                             "  var lit: Cell := agent_cell()\n"
                             "  var four: Cell := agent_cell()\n"
                             "  var note_cell: Cell := agent_cell()\n"
                             "  var empty: Cell := agent_cell()\n"
                             "  var gvc: Cell := agent_cell()\n"
                             "  var child: Cell := agent_cell()\n"
                             "  var vcell: Cell := agent_cell()\n"
                             "  var misschild: Cell := agent_cell()\n"
                             "  var nm: Opt<Str> := none\n"
                             "  var gv: Opt<Cell> := none\n"
                             "  var g: Opt<Cell> := none\n"
                             "  var cn: Opt<Str> := none\n"
                             "  var vn: Opt<Cell> := none\n"
                             "  var enm: Opt<Str> := none\n"
                             "  var eg: Opt<Cell> := none\n"
                             "  var kind: Str := \"\"\n"
                             "  var name_text: Str := \"\"\n"
                             "  var annot: Str := \"\"\n"
                             "  var child_kind: Str := \"\"\n"
                             "  var child_text: Str := \"\"\n"
                             "  var note: Str := \"\"\n"
                             "  var miss_name: Str := \"\"\n"
                             "  var miss_child_text: Str := \"\"\n"
                             "  on Probe {\n"
                             "    node := zz.make_cell(\"bin.add\")\n"
                             "    plus := zz.make_cell(\"+\")\n"
                             "    set_link(node, \"d.name\", plus)\n"
                             "    ty := zz.make_cell(\"Int\")\n"
                             "    set_values(node, ty)\n"
                             "    lit := zz.make_cell(\"lit.int\")\n"
                             "    four := zz.make_cell(\"4\")\n"
                             "    set_link(lit, \"d.name\", four)\n"
                             "    set_link(node, \"d.grab\", lit)\n"
                             "    note_cell := zz.make_cell(\"line-note\")\n"
                             "    set_var(node, \"note\", note_cell)\n"
                             "    empty := zz.make_cell(\"empty\")\n"
                             "    kind := zz.text_of(node)\n"
                             "    nm := label_of(node)\n"
                             "    name_text := nm ?? \"NONAME\"\n"
                             "    gv := values_of(node)\n"
                             "    gvc := gv ?? node\n"
                             "    annot := zz.text_of(gvc)\n"
                             "    g := grab_of(node)\n"
                             "    child := g ?? node\n"
                             "    child_kind := zz.text_of(child)\n"
                             "    cn := label_of(child)\n"
                             "    child_text := cn ?? \"NOCHILDNAME\"\n"
                             "    vn := var_of(node, \"note\")\n"
                             "    vcell := vn ?? node\n"
                             "    note := zz.text_of(vcell)\n"
                             "    enm := label_of(empty)\n"
                             "    miss_name := enm ?? \"MISS\"\n"
                             "    eg := grab_of(empty)\n"
                             "    misschild := eg ?? empty\n"
                             "    miss_child_text := zz.text_of(misschild)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readStr = [&](std::string_view name) -> std::string {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return "<no-record>";
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.textOf(*val) : "<no-value>";
  };

  EXPECT_EQ(readStr("kind"), "bin.add");
  EXPECT_EQ(readStr("name_text"), "+");
  EXPECT_EQ(readStr("annot"), "Int");
  EXPECT_EQ(readStr("child_kind"), "lit.int");
  EXPECT_EQ(readStr("child_text"), "4");
  EXPECT_EQ(readStr("note"), "line-note");
  EXPECT_EQ(readStr("miss_name"), "MISS");
  EXPECT_EQ(readStr("miss_child_text"), "empty");
}

TEST(VagentExecutorTest, ZigzagFollowWalksDimChainInLoop) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var node: Cell := agent_cell()\n"
                             "  var c0: Cell := agent_cell()\n"
                             "  var c1: Cell := agent_cell()\n"
                             "  var c2: Cell := agent_cell()\n"
                             "  var cur: Opt<Cell> := none\n"
                             "  var cell: Cell := agent_cell()\n"
                             "  var out: Str := \"\"\n"
                             "  var first: Str := \"\"\n"
                             "  on Probe {\n"
                             "    node := zz.make_cell(\"root\")\n"
                             "    c0 := zz.make_cell(\"zero\")\n"
                             "    c1 := zz.make_cell(\"one\")\n"
                             "    c2 := zz.make_cell(\"two\")\n"
                             "    set_link(node, \"d.grab\", c0)\n"
                             "    set_link(c0, \"d.step\", c1)\n"
                             "    set_link(c1, \"d.step\", c2)\n"
                             "    let head := zz.follow(node, \"d.grab\")\n"
                             "    first := zz.text_of(head!)\n"
                             "    cur := zz.follow(node, \"d.grab\")\n"
                             "    while cur != none do {\n"
                             "      cell := cur!\n"
                             "      out := out ++ zz.text_of(cell) ++ \",\"\n"
                             "      cur := zz.follow(cell, \"d.step\")\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto readStr = [&](std::string_view name) -> std::string {
    const auto rec =
        varsRecord(arena, h.ctx.core, image->agentCell, name, false);
    if (!rec) return "<no-record>";
    const auto val =
        arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? arena.textOf(*val) : "<no-value>";
  };

  EXPECT_EQ(readStr("first"), "zero");
  EXPECT_EQ(readStr("out"), "zero,one,two,");
}

TEST(VagentExecutorTest, OptCellPayloadRoundTripsThroughEmit) {
  // The stage-product channel: StageCompleted{product: Opt<Cell>} is
  // the contract compiler.vagent declares. The producer is a
  // spine-bodied member def bound by `let product := payload()` — the
  // member:call result lands on the agent vars record's var.slot, and
  // the emit-field resolver reads that live value cell. marshalTerm
  // stores the field as a term child and factValue reads it back —
  // this pins down which convention the receiver actually sees for an
  // Opt<Cell> param.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Go\n"
                             "event StageRequest { stage: Str, module: Str,"
                             " agent: Str, input: Opt<Cell> }\n"
                             "agent A {\n"
                             "  def payload(): Cell {\n"
                             "    let c := zz.make_cell(\"payload-text\")\n"
                             "    c\n"
                             "  }\n"
                             "  on Go {\n"
                             "    let product := payload()\n"
                             "    emit StageRequest{stage: \"lex\","
                             " module: \"m\", agent: \"L\", input: product}\n"
                             "  }\n"
                             "}\n"
                             "agent B {\n"
                             "  var got_stage: Str := \"\"\n"
                             "  var got_text: Str := \"\"\n"
                             "  on StageRequest as a {\n"
                             "    got_stage := a.stage\n"
                             "    let c := a.input ?? agent_cell()\n"
                             "    got_text := zz.text_of(c)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_EQ(image->agents.size(), 2u);

  ASSERT_TRUE(exec(h.execution("Go", 1), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, image->agents[0]);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "emit");
  const auto deliveries = VagentExecutor::route(h.ctx.arena, h.ctx.core,
                                                h.ctx.core.home(), outbox[0]);
  ASSERT_FALSE(deliveries.empty());
  for (const auto &d : deliveries) exec.deliver(h.ctx.arena, h.ctx.core, d);
  ASSERT_TRUE(exec(h.execution("", 2), h.ctx));

  const auto readStr = [&](CellRef agent, std::string_view name) {
    const auto rec = varsRecord(h.ctx.arena, h.ctx.core, agent, name, false);
    if (!rec) return std::string{"<no-record>"};
    const auto val =
        h.ctx.arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? std::string{h.ctx.arena.textOf(*val)} : std::string{"<none>"};
  };
  EXPECT_EQ(readStr(image->agents[1], "got_stage"), "lex");
  EXPECT_EQ(readStr(image->agents[1], "got_text"), "payload-text");
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StageRequestDispatchRoundTripsProduct) {
  // The in-language stage-entry pattern compiler.vagent's contract
  // declares. Static agent decls aren't Agent-typed values, so `for`
  // can't name them — the contract's stage/module/agent strings are
  // the dispatch key instead: an untargeted emit broadcasts the
  // StageRequest to every member, each pass agent self-selects with a
  // `where` guard on the delivered fields, unwraps the Opt<Cell>
  // input, and answers StageCompleted the same broadcast way for the
  // orchestrator's guarded clause to collect. The pass agent's stage
  // def takes the unwrapped cell as a param and returns the product —
  // the real stage-entry shape.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower(
      "module demo\n"
      "import std:meta\n"
      "import std:zigzag as zz\n"
      "event Go\n"
      "event StageRequest { stage: Str, module: Str, agent: Str,"
      " input: Opt<Cell> }\n"
      "event StageCompleted { stage: Str, product: Opt<Cell> }\n"
      "agent Orchestrator {\n"
      "  var got_stage: Str := \"\"\n"
      "  var got_text: Str := \"\"\n"
      "  def seed(): Cell {\n"
      "    let c := zz.make_cell(\"source-text\")\n"
      "    c\n"
      "  }\n"
      "  on Go {\n"
      "    let input := seed()\n"
      "    emit StageRequest{stage: \"lex\", module: \"m\", agent: \"Pass\","
      " input: input}\n"
      "  }\n"
      "  on StageCompleted as a where a.stage == \"lex\" {\n"
      "    got_stage := a.stage\n"
      "    let c := a.product ?? agent_cell()\n"
      "    got_text := zz.text_of(c)\n"
      "  }\n"
      "}\n"
      "agent PassAgent {\n"
      "  var saw_stage: Str := \"\"\n"
      "  var saw_text: Str := \"\"\n"
      "  def transform(c: Cell): Cell {\n"
      "    let t := zz.text_of(c)\n"
      "    let r := zz.make_cell(t ++ \"-done\")\n"
      "    r\n"
      "  }\n"
      "  on StageRequest as a where a.agent == \"Pass\" {\n"
      "    saw_stage := a.stage\n"
      "    let src := a.input ?? agent_cell()\n"
      "    saw_text := zz.text_of(src)\n"
      "    let product := transform(src)\n"
      "    emit StageCompleted{stage: saw_stage, product: product}\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);
  ASSERT_EQ(image->agents.size(), 2u);

  const auto routeDeliver = [&](CellRef from) {
    const auto outbox =
        VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, from);
    for (const auto &e : outbox) {
      const auto deliveries =
          VagentExecutor::route(h.ctx.arena, h.ctx.core, h.ctx.core.home(), e);
      for (const auto &d : deliveries) exec.deliver(h.ctx.arena, h.ctx.core, d);
    }
  };

  ASSERT_TRUE(exec(h.execution("Go", 1), h.ctx));
  routeDeliver(image->agents[0]);
  ASSERT_TRUE(exec(h.execution("", 2), h.ctx));

  const auto readStr = [&](CellRef agent, std::string_view name) {
    const auto rec = varsRecord(h.ctx.arena, h.ctx.core, agent, name, false);
    if (!rec) return std::string{"<no-record>"};
    const auto val =
        h.ctx.arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? std::string{h.ctx.arena.textOf(*val)} : std::string{"<none>"};
  };
  EXPECT_EQ(readStr(image->agents[1], "saw_stage"), "lex");
  EXPECT_EQ(readStr(image->agents[1], "saw_text"), "source-text");
  routeDeliver(image->agents[1]);
  // spawnSequence selects the member by flat directory index — the
  // orchestrator's second turn reuses sequence 1.
  const auto t3 = exec(h.execution("", 1), h.ctx);
  ASSERT_TRUE(t3) << static_cast<int>(t3.error());
  EXPECT_EQ(readStr(image->agents[0], "got_stage"), "lex");
  EXPECT_EQ(readStr(image->agents[0], "got_text"), "source-text-done");
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StageRequestChainsProductsAcrossModules) {
  // The stdlib shape: compiler.vagent's orchestrator and a pass module
  // lowered as separate modules into one arena. Each module declares
  // its own copy of the contract events — same-named event symbols are
  // module-local, route() collects every match by percept name, and
  // each clause's +d.holder owner picks its agent. Products still
  // chain: StageCompleted.product becomes the next StageRequest's
  // input across the directory boundary.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto imageA = h.lower(
      "module orchestrator\n"
      "import std:meta\n"
      "import std:zigzag as zz\n"
      "event Go\n"
      "event StageRequest { stage: Str, module: Str, agent: Str,"
      " input: Opt<Cell> }\n"
      "event StageCompleted { stage: Str, product: Opt<Cell> }\n"
      "event CompileCompleted { image: Str, stages: Int }\n"
      "agent Orchestrator {\n"
      "  var lex_text: Str := \"\"\n"
      "  var parse_text: Str := \"\"\n"
      "  var stages_done: Int := 0\n"
      "  def seed(): Cell {\n"
      "    let c := zz.make_cell(\"source-text\")\n"
      "    c\n"
      "  }\n"
      "  on Go {\n"
      "    let input := seed()\n"
      "    emit StageRequest{stage: \"lex\", module: \"m\", agent: \"Pass\","
      " input: input}\n"
      "  }\n"
      "  on StageCompleted as a where a.stage == \"lex\" {\n"
      "    let c := a.product ?? agent_cell()\n"
      "    lex_text := zz.text_of(c)\n"
      "    stages_done := stages_done + 1\n"
      "    emit StageRequest{stage: \"parse\", module: \"m\", agent: \"Pass\","
      " input: c}\n"
      "  }\n"
      "  on StageCompleted as a where a.stage == \"parse\" {\n"
      "    let c := a.product ?? agent_cell()\n"
      "    parse_text := zz.text_of(c)\n"
      "    stages_done := stages_done + 1\n"
      "    emit CompileCompleted{image: \"vagent.image\","
      " stages: stages_done}\n"
      "  }\n"
      "}\n");
  ASSERT_TRUE(imageA);
  const auto imageB =
      h.lower("module passmod\n"
              "import std:meta\n"
              "import std:zigzag as zz\n"
              "event StageRequest { stage: Str, module: Str, agent: Str,"
              " input: Opt<Cell> }\n"
              "event StageCompleted { stage: Str, product: Opt<Cell> }\n"
              "agent PassAgent {\n"
              "  var call_count: Int := 0\n"
              "  var last_stage: Str := \"\"\n"
              "  def transform(c: Cell): Cell {\n"
              "    let t := zz.text_of(c)\n"
              "    let r := zz.make_cell(t ++ \"-done\")\n"
              "    r\n"
              "  }\n"
              "  on StageRequest as a where a.agent == \"Pass\" {\n"
              "    last_stage := a.stage\n"
              "    call_count := call_count + 1\n"
              "    let src := a.input ?? agent_cell()\n"
              "    let product := transform(src)\n"
              "    emit StageCompleted{stage: last_stage, product: product}\n"
              "  }\n"
              "}\n");
  ASSERT_TRUE(imageB);
  ASSERT_EQ(imageA->agents.size(), 1u);
  ASSERT_EQ(imageB->agents.size(), 1u);
  const CellRef orch = imageA->agents[0];
  const CellRef pass = imageB->agents[0];

  const auto routeDeliver = [&](CellRef from) {
    const auto outbox =
        VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, from);
    for (const auto &e : outbox) {
      const auto deliveries =
          VagentExecutor::route(h.ctx.arena, h.ctx.core, h.ctx.core.home(), e);
      for (const auto &d : deliveries) exec.deliver(h.ctx.arena, h.ctx.core, d);
    }
  };
  const auto readStr = [&](CellRef agent, std::string_view name) {
    const auto rec = varsRecord(h.ctx.arena, h.ctx.core, agent, name, false);
    if (!rec) return std::string{"<no-record>"};
    const auto val =
        h.ctx.arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? std::string{h.ctx.arena.textOf(*val)} : std::string{"<none>"};
  };

  // Orchestrator (seq 1 — first member of its directory) emits lex;
  // the broadcast reaches both directories, PassAgent (seq 2 — second
  // member overall) answers; each StageCompleted chains the next
  // request until parse closes the walk.
  ASSERT_TRUE(exec(h.execution("Go", 1), h.ctx));
  routeDeliver(orch);
  ASSERT_TRUE(exec(h.execution("", 2), h.ctx));
  routeDeliver(pass);
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  routeDeliver(orch);
  ASSERT_TRUE(exec(h.execution("", 2), h.ctx));
  routeDeliver(pass);
  const auto t5 = exec(h.execution("", 1), h.ctx);
  ASSERT_TRUE(t5) << static_cast<int>(t5.error());

  EXPECT_EQ(h.varInt(pass, "call_count").value_or(-1), 2);
  EXPECT_EQ(readStr(pass, "last_stage"), "parse");
  EXPECT_EQ(readStr(orch, "lex_text"), "source-text-done");
  EXPECT_EQ(readStr(orch, "parse_text"), "source-text-done-done");
  EXPECT_EQ(h.varInt(orch, "stages_done").value_or(-1), 2);
  EXPECT_EQ(h.ctx.arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, ZigzagCellChainStackWalksTree) {
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent A {\n"
                             "  var out: Str := \"\"\n"
                             "  var bottom: Cell := agent_cell()\n"
                             "  var top: Cell := agent_cell()\n"
                             "  var node: Cell := agent_cell()\n"
                             "  var ac: Opt<Cell> := none\n"
                             "  var ck: Opt<Cell> := none\n"
                             "  var child: Cell := agent_cell()\n"
                             "  var sn: Cell := agent_cell()\n"
                             "  var root: Cell := agent_cell()\n"
                             "  var a: Cell := agent_cell()\n"
                             "  var a1: Cell := agent_cell()\n"
                             "  var b: Cell := agent_cell()\n"
                             "  on Probe {\n"
                             "    root := zz.make_cell(\"root\")\n"
                             "    a := zz.make_cell(\"A\")\n"
                             "    a1 := zz.make_cell(\"a1\")\n"
                             "    b := zz.make_cell(\"B\")\n"
                             "    zz.set_link(root, \"d.grab\", a)\n"
                             "    zz.set_link(a, \"d.step\", b)\n"
                             "    zz.set_link(a, \"d.grab\", a1)\n"
                             "    bottom := zz.make_cell(\"BOT\")\n"
                             "    top := bottom\n"
                             "    sn := zz.make_cell(\"stk\")\n"
                             "    zz.set_link(sn, \"d.step\", top)\n"
                             "    zz.set_link(sn, \"d.values\", root)\n"
                             "    top := sn\n"
                             "    while top != bottom do {\n"
                             "      ac := zz.follow(top, \"d.values\")\n"
                             "      node := ac!\n"
                             "      ac := zz.follow(top, \"d.step\")\n"
                             "      top := ac!\n"
                             "      out := out ++ zz.text_of(node) ++ \",\"\n"
                             "      ck := zz.follow(node, \"d.grab\")\n"
                             "      while ck != none do {\n"
                             "        child := ck!\n"
                             "        sn := zz.make_cell(\"stk\")\n"
                             "        zz.set_link(sn, \"d.step\", top)\n"
                             "        zz.set_link(sn, \"d.values\", child)\n"
                             "        top := sn\n"
                             "        ck := zz.follow(child, \"d.step\")\n"
                             "      }\n"
                             "    }\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));
  auto &arena = h.ctx.arena;

  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "out", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), "root,B,A,a1,");
}

TEST(VagentExecutorTest, R1ReaderDumpsExprPreOrder) {
  ExecutorHarness h;
  VagentExecutor exec;

  // Marshal a real parsed expression into the harness arena — the same
  // cells a compiler pass would read.
  auto exprRes = Parser("1 + 2 * 3").parseExpression();
  ASSERT_TRUE(exprRes.has_value());
  auto astRootRes = marshalAstToR1(h.ctx.arena, h.ctx.core, **exprRes);
  ASSERT_TRUE(astRootRes.has_value());
  const CellRef astRoot = *astRootRes;

  // The .vagent reader: iterative DFS over the grab->step child chain via
  // the cell-chain stack, emitting kind[:name] pre-order. Children are
  // pushed forward so they pop last-sibling-first — the same reverse
  // sibling order the C++ reference walker below uses.
  const auto image = h.lower(
      "module reader\n"
      "import std:meta\n"
      "import std:zigzag as zz\n"
      "event Probe\n"
      "agent R {\n"
      "  var out: Str := \"\"\n"
      "  var bottom: Cell := agent_cell()\n"
      "  var top: Cell := agent_cell()\n"
      "  var node: Cell := agent_cell()\n"
      "  var ac: Opt<Cell> := none\n"
      "  var ck: Opt<Cell> := none\n"
      "  var child: Cell := agent_cell()\n"
      "  var sn: Cell := agent_cell()\n"
      "  var root: Cell := agent_cell()\n"
      "  var agentc: Cell := agent_cell()\n"
      "  var nm: Opt<Cell> := none\n"
      "  var suffix: Str := \"\"\n"
      "  on Probe {\n"
      "    agentc := agent_cell()\n"
      "    root := zz.follow(agentc, \"d.r1ast\")!\n"
      "    bottom := zz.make_cell(\"BOT\")\n"
      "    top := bottom\n"
      "    sn := zz.make_cell(\"stk\")\n"
      "    zz.set_link(sn, \"d.step\", top)\n"
      "    zz.set_link(sn, \"d.values\", root)\n"
      "    top := sn\n"
      "    while top != bottom do {\n"
      "      ac := zz.follow(top, \"d.values\")\n"
      "      node := ac!\n"
      "      ac := zz.follow(top, \"d.step\")\n"
      "      top := ac!\n"
      "      out := out ++ zz.text_of(node)\n"
      "      nm := zz.follow(node, \"d.name\")\n"
      "      suffix := if nm != none then \":\" ++ zz.text_of(nm!) else \"\"\n"
      "      out := out ++ suffix ++ \",\"\n"
      "      ck := zz.follow(node, \"d.grab\")\n"
      "      while ck != none do {\n"
      "        child := ck!\n"
      "        sn := zz.make_cell(\"stk\")\n"
      "        zz.set_link(sn, \"d.step\", top)\n"
      "        zz.set_link(sn, \"d.values\", child)\n"
      "        top := sn\n"
      "        ck := zz.follow(child, \"d.step\")\n"
      "      }\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);

  // Inject the marshaled root onto the agent cell so zz.follow can reach it.
  const auto dim = h.ctx.core.findOrMintDimension("d.r1ast");
  ASSERT_TRUE(h.ctx.core.setLink(image->agentCell, dim, DimVector::POS, astRoot)
                  .has_value());

  // C++ reference walker: identical pre-order dump, children visited
  // last-sibling-first to match the stack's reverse push order.
  auto &arena                              = h.ctx.arena;
  const auto &dims                         = h.ctx.core.dims();
  std::function<std::string(CellRef)> dump = [&](CellRef cell) -> std::string {
    std::string s = arena.textOf(cell);
    if (const auto n = arena.linked(cell, dims.name, DimVector::POS))
      s += ":" + arena.textOf(*n);
    s += ",";
    std::vector<CellRef> kids;
    for (auto c = arena.linked(cell, dims.grab, DimVector::POS); c;
         c      = arena.linked(*c, dims.step, DimVector::POS))
      kids.push_back(*c);
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) s += dump(*it);
    return s;
  };
  const std::string expected = dump(astRoot);
  EXPECT_EQ(expected, "binary:+,binary:*,lit.int:3,lit.int:2,lit.int:1,");

  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));

  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "out", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, dims.values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), expected);
}

TEST(VagentExecutorTest, R1ReaderDumpsVarsRecords) {
  ExecutorHarness h;
  VagentExecutor exec;

  // `for i in xs do i` binds `i` — the for-node carries a "binding" vars
  // record (text) beside the int64 "line"/"col" scalars every node gets.
  auto exprRes = Parser("for i in xs do i").parseExpression();
  ASSERT_TRUE(exprRes.has_value());
  auto astRootRes = marshalAstToR1(h.ctx.arena, h.ctx.core, **exprRes);
  ASSERT_TRUE(astRootRes.has_value());
  const CellRef astRoot = *astRootRes;

  // Walk the root's +d.vars rank: each record's text is its key and its
  // +d.values link is the value. zz.int_of classifies int64 scalars
  // (line/col) from text cells (binding) — the typed read text_of lacks.
  const auto image = h.lower(
      "module reader\n"
      "import std:meta\n"
      "import std:zigzag as zz\n"
      "event Probe\n"
      "agent R {\n"
      "  var vout: Str := \"\"\n"
      "  var root: Cell := agent_cell()\n"
      "  var agentc: Cell := agent_cell()\n"
      "  var vr: Opt<Cell> := none\n"
      "  var vrec: Cell := agent_cell()\n"
      "  var vv: Opt<Cell> := none\n"
      "  var vc: Cell := agent_cell()\n"
      "  var iv: Opt<Int> := none\n"
      "  var seg: Str := \"\"\n"
      "  on Probe {\n"
      "    agentc := agent_cell()\n"
      "    root := zz.follow(agentc, \"d.r1ast\")!\n"
      "    vr := zz.follow(root, \"d.record-key\")\n"
      "    while vr != none do {\n"
      "      vrec := vr!\n"
      "      vv := zz.follow(vrec, \"d.values\")\n"
      "      vc := vv ?? root\n"
      "      iv := zz.int_of(vc)\n"
      "      seg := if iv != none then \"int:\" ++ int_to_str(iv!) else "
      "\"text:\" ++ zz.text_of(vc)\n"
      "      vout := vout ++ zz.text_of(vrec) ++ \"=\" ++ seg ++ \",\"\n"
      "      vr := zz.follow(vrec, \"d.record-key\")\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);

  const auto dim = h.ctx.core.findOrMintDimension("d.r1ast");
  ASSERT_TRUE(h.ctx.core.setLink(image->agentCell, dim, DimVector::POS, astRoot)
                  .has_value());

  // C++ reference: same record-key walk, classifying int64 scalars from
  // text the way zz.int_of/zz.text_of do.
  auto &arena          = h.ctx.arena;
  const auto &dims     = h.ctx.core.dims();
  const auto recordKey = xanadu::vagent::recordKeyDim(h.ctx.core);
  std::string expected;
  for (auto rec = arena.linked(astRoot, recordKey, DimVector::POS); rec;
       rec      = arena.linked(*rec, recordKey, DimVector::POS)) {
    expected += arena.textOf(*rec) + "=";
    const auto val = arena.linked(*rec, dims.values, DimVector::POS);
    if (!val) {
      expected += "none,";
      continue;
    }
    if (const auto n = arena.asInt64(*val))
      expected += "int:" + std::to_string(*n) + ",";
    else
      expected += "text:" + arena.textOf(*val) + ",";
  }

  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));

  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "vout", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, dims.values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), expected);
  EXPECT_EQ(expected, "line=int:1,col=int:1,binding=text:i,");
}

TEST(VagentExecutorTest, R1ReaderDumpsProgramFieldFaithful) {
  ExecutorHarness h;
  VagentExecutor exec;

  // Marshal a whole parsed program — decls, params, members, on-clauses —
  // into R1 cells, the same surface a compiler pass would consume.
  auto artifacts = compileArtifacts("module demo\n"
                                    "event Tick\n"
                                    "predicate weather(s: Str)\n"
                                    "agent A { on Tick where 1 < 2 { } }\n");
  ASSERT_TRUE(artifacts.has_value());
  auto astRootRes =
      marshalProgramToR1(h.ctx.arena, h.ctx.core, artifacts->program);
  ASSERT_TRUE(astRootRes.has_value());
  const CellRef astRoot = *astRootRes;

  // Field-faithful reader: iterative DFS over the grab->step child spine.
  // Each popped node emits kind[:name][|type][vars], where vars walks the
  // +d.vars rank — int64 scalars via zz.int_of, sub-AST values detected by
  // their +d.name link (every AST node carries one; bare text cells do
  // not) and pushed back onto the same stack so guard/recovery/trigger/
  // initializer sub-trees recurse iteratively, everything else as text.
  // Children push forward so they pop last-sibling-first, matching the
  // C++ reference's reverse recursion; vars sub-ASTs sit below the spine
  // children and pop after, in reverse vars-rank order.
  const auto image = h.lower(
      "module reader\n"
      "import std:meta\n"
      "import std:zigzag as zz\n"
      "event Probe\n"
      "agent R {\n"
      "  var out: Str := \"\"\n"
      "  var bottom: Cell := agent_cell()\n"
      "  var top: Cell := agent_cell()\n"
      "  var node: Cell := agent_cell()\n"
      "  var ac: Opt<Cell> := none\n"
      "  var ck: Opt<Cell> := none\n"
      "  var child: Cell := agent_cell()\n"
      "  var sn: Cell := agent_cell()\n"
      "  var root: Cell := agent_cell()\n"
      "  var agentc: Cell := agent_cell()\n"
      "  var nm: Opt<Cell> := none\n"
      "  var ty: Opt<Cell> := none\n"
      "  var vr: Opt<Cell> := none\n"
      "  var vrec: Cell := agent_cell()\n"
      "  var vv: Opt<Cell> := none\n"
      "  var vc: Cell := agent_cell()\n"
      "  var iv: Opt<Int> := none\n"
      "  var vnm: Opt<Cell> := none\n"
      "  var seg: Str := \"\"\n"
      "  var vark: Str := \"\"\n"
      "  on Probe {\n"
      "    agentc := agent_cell()\n"
      "    root := zz.follow(agentc, \"d.r1ast\")!\n"
      "    bottom := zz.make_cell(\"BOT\")\n"
      "    top := bottom\n"
      "    sn := zz.make_cell(\"stk\")\n"
      "    zz.set_link(sn, \"d.step\", top)\n"
      "    zz.set_link(sn, \"d.values\", root)\n"
      "    top := sn\n"
      "    while top != bottom do {\n"
      "      ac := zz.follow(top, \"d.values\")\n"
      "      node := ac!\n"
      "      ac := zz.follow(top, \"d.step\")\n"
      "      top := ac!\n"
      "      out := out ++ zz.text_of(node)\n"
      "      nm := zz.follow(node, \"d.name\")\n"
      "      ty := zz.follow(node, \"d.values\")\n"
      "      out := out ++ (if nm != none then \":\" ++ zz.text_of(nm!) else "
      "\"\")\n"
      "      out := out ++ (if ty != none then \"|\" ++ zz.text_of(ty!) else "
      "\"\")\n"
      "      vark := \"\"\n"
      "      vr := zz.follow(node, \"d.record-key\")\n"
      "      while vr != none do {\n"
      "        vrec := vr!\n"
      "        vv := zz.follow(vrec, \"d.values\")\n"
      "        vc := vv ?? vrec\n"
      "        iv := zz.int_of(vc)\n"
      "        vnm := zz.follow(vc, \"d.name\")\n"
      "        seg := if vv == none then \"none\"\n"
      "               else if iv != none then \"i\" ++ int_to_str(iv!)\n"
      "               else if vnm != none then \"a\" ++ zz.text_of(vc)\n"
      "               else \"t\" ++ zz.text_of(vc)\n"
      "        vark := vark ++ zz.text_of(vrec) ++ \"=\" ++ seg ++ \";\"\n"
      // A vars value carrying +d.name is itself an AST node (guard,
      // recovery, trigger, initializer, scope…). Push it on the same
      // cell-chain stack so the walk recurses into it iteratively — no
      // def reentrancy needed. `if` is expression-only, so non-AST
      // values orphan the frame (top unchanged) rather than skip a
      // statement; the stray cell is never linked into the walk.
      "        sn := zz.make_cell(\"stk\")\n"
      "        zz.set_link(sn, \"d.step\", top)\n"
      "        zz.set_link(sn, \"d.values\", vc)\n"
      "        top := if vnm != none then sn else top\n"
      "        vr := zz.follow(vrec, \"d.record-key\")\n"
      "      }\n"
      "      out := out ++ \"[\" ++ vark ++ \"],\"\n"
      "      ck := zz.follow(node, \"d.grab\")\n"
      "      while ck != none do {\n"
      "        child := ck!\n"
      "        sn := zz.make_cell(\"stk\")\n"
      "        zz.set_link(sn, \"d.step\", top)\n"
      "        zz.set_link(sn, \"d.values\", child)\n"
      "        top := sn\n"
      "        ck := zz.follow(child, \"d.step\")\n"
      "      }\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);

  const auto dim = h.ctx.core.findOrMintDimension("d.r1ast");
  ASSERT_TRUE(h.ctx.core.setLink(image->agentCell, dim, DimVector::POS, astRoot)
                  .has_value());

  // C++ reference: identical field-faithful dump. Children recurse
  // last-sibling-first to match the stack's reverse push order.
  auto &arena                              = h.ctx.arena;
  const auto &dims                         = h.ctx.core.dims();
  std::function<std::string(CellRef)> dump = [&](CellRef cell) -> std::string {
    std::string s = arena.textOf(cell);
    if (const auto n = arena.linked(cell, dims.name, DimVector::POS))
      s += ":" + arena.textOf(*n);
    if (const auto t = arena.linked(cell, dims.values, DimVector::POS))
      s += "|" + arena.textOf(*t);
    s += "[";
    for (auto rec = arena.linked(cell, recordKeyDim(h.ctx.core), DimVector::POS); rec;
         rec      = arena.linked(*rec, recordKeyDim(h.ctx.core), DimVector::POS)) {
      s += arena.textOf(*rec) + "=";
      const auto val = arena.linked(*rec, dims.values, DimVector::POS);
      if (!val) {
        s += "none;";
      } else if (const auto n = arena.asInt64(*val)) {
        s += "i" + std::to_string(*n) + ";";
      } else if (arena.linked(*val, dims.name, DimVector::POS)) {
        s += "a" + arena.textOf(*val) + ";";
      } else {
        s += "t" + arena.textOf(*val) + ";";
      }
    }
    s += "],";
    std::vector<CellRef> kids;
    for (auto c = arena.linked(cell, dims.grab, DimVector::POS); c;
         c      = arena.linked(*c, dims.step, DimVector::POS))
      kids.push_back(*c);
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) s += dump(*it);
    // Vars values carrying +d.name are sub-ASTs the .vagent walk pushes
    // onto the same stack during the vars scan — they sit below the spine
    // children, so they pop after, in reverse vars-rank order.
    std::vector<CellRef> varsubs;
    for (auto rec = arena.linked(cell, recordKeyDim(h.ctx.core), DimVector::POS); rec;
         rec      = arena.linked(*rec, recordKeyDim(h.ctx.core), DimVector::POS)) {
      const auto val = arena.linked(*rec, dims.values, DimVector::POS);
      if (val && arena.linked(*val, dims.name, DimVector::POS))
        varsubs.push_back(*val);
    }
    for (auto it = varsubs.rbegin(); it != varsubs.rend(); ++it) s += dump(*it);
    return s;
  };
  const std::string expected = dump(astRoot);
  // A real program marshals to a multi-decl tree — decls, params, the
  // on-clause — so the faithful dump is far from a bare root. The floor
  // guards against a degenerate both-sides-empty false pass.
  EXPECT_GT(expected.size(), 200u);
  // The guard/trigger vars sub-ASTs must appear BOTH as a<kind> markers
  // in the parent's vars AND as their own expanded node lines — the
  // latter only appears if the walk recursed into them.
  EXPECT_NE(expected.find("guard=abinary"), std::string::npos);
  EXPECT_NE(expected.find("trigger=aident"), std::string::npos);
  EXPECT_NE(expected.find("binary:<"), std::string::npos);
  EXPECT_NE(expected.find("ident:Tick"), std::string::npos);

  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));

  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "out", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, dims.values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), expected);
}

TEST(VagentExecutorTest, DeclCatalogPass) {
  ExecutorHarness h;
  VagentExecutor exec;

  // A real program whose decl.* nodes (top-level and the handler member
  // nested under the agent) the catalog must name.
  auto artifacts = compileArtifacts("module demo\n"
                                    "event Tick\n"
                                    "predicate weather(s: Str)\n"
                                    "agent A { on Tick where 1 < 2 { } }\n");
  ASSERT_TRUE(artifacts.has_value());
  auto astRootRes =
      marshalProgramToR1(h.ctx.arena, h.ctx.core, artifacts->program);
  ASSERT_TRUE(astRootRes.has_value());
  const CellRef astRoot = *astRootRes;

  // Spine-only DFS (decls never hide in +d.vars sub-ASTs): emit
  // kind:name for every decl.* node. is_decl is a member def — the
  // correct kR1AstKinds classifier ast.vagent's stale tags diverge from.
  const auto image = h.lower("module catalog\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent C {\n"
                             "  var out: Str := \"\"\n"
                             "  var bottom: Cell := agent_cell()\n"
                             "  var top: Cell := agent_cell()\n"
                             "  var node: Cell := agent_cell()\n"
                             "  var ac: Opt<Cell> := none\n"
                             "  var ck: Opt<Cell> := none\n"
                             "  var child: Cell := agent_cell()\n"
                             "  var sn: Cell := agent_cell()\n"
                             "  var root: Cell := agent_cell()\n"
                             "  var agentc: Cell := agent_cell()\n"
                             "  var nm: Opt<Cell> := none\n"
                             "  var kind: Str := \"\"\n"
                             "  var piece: Str := \"\"\n"
                             "  var isd: Bool := false\n"
                             "  def is_decl(k: Str): Bool {\n"
                             "    if k == \"decl.agent\" then true\n"
                             "    else if k == \"decl.event\" then true\n"
                             "    else if k == \"decl.record\" then true\n"
                             "    else if k == \"decl.predicate\" then true\n"
                             "    else if k == \"decl.question\" then true\n"
                             "    else if k == \"decl.capacity\" then true\n"
                             "    else if k == \"decl.skill\" then true\n"
                             "    else if k == \"decl.behavior\" then true\n"
                             "    else if k == \"decl.goal\" then true\n"
                             "    else if k == \"decl.plan\" then true\n"
                             "    else if k == \"decl.fn\" then true\n"
                             "    else if k == \"decl.answer\" then true\n"
                             "    else if k == \"decl.handler\" then true\n"
                             "    else if k == \"decl.field\" then true\n"
                             "    else if k == \"decl.uses\" then true\n"
                             "    else if k == \"decl.install\" then true\n"
                             "    else if k == \"decl.behavioruse\" then true\n"
                             "    else if k == \"decl.belief\" then true\n"
                             "    else if k == \"decl.lifecycle\" then true\n"
                             "    else false\n"
                             "  }\n"
                             "  on Probe {\n"
                             "    agentc := agent_cell()\n"
                             "    root := zz.follow(agentc, \"d.r1ast\")!\n"
                             "    bottom := zz.make_cell(\"BOT\")\n"
                             "    top := bottom\n"
                             "    sn := zz.make_cell(\"stk\")\n"
                             "    zz.set_link(sn, \"d.step\", top)\n"
                             "    zz.set_link(sn, \"d.values\", root)\n"
                             "    top := sn\n"
                             "    while top != bottom do {\n"
                             "      ac := zz.follow(top, \"d.values\")\n"
                             "      node := ac!\n"
                             "      ac := zz.follow(top, \"d.step\")\n"
                             "      top := ac!\n"
                             "      kind := zz.text_of(node)\n"
                             "      nm := zz.follow(node, \"d.name\")\n"
                             "      piece := kind ++ (if nm != none then \":\" "
                             "++ zz.text_of(nm!) else \"\") ++ \",\"\n"
                             "      isd := is_decl(kind)\n"
                             "      if isd == true then {\n"
                             "        out := out ++ piece\n"
                             "      }\n"
                             "      ck := zz.follow(node, \"d.grab\")\n"
                             "      while ck != none do {\n"
                             "        child := ck!\n"
                             "        sn := zz.make_cell(\"stk\")\n"
                             "        zz.set_link(sn, \"d.step\", top)\n"
                             "        zz.set_link(sn, \"d.values\", child)\n"
                             "        top := sn\n"
                             "        ck := zz.follow(child, \"d.step\")\n"
                             "      }\n"
                             "    }\n"
                             "  }\n"
                             "}\n");
  ASSERT_TRUE(image);

  // C++ reference: spine DFS, emit kind:name for decl.* nodes in the same
  // reverse-sibling pop order (children pushed forward).
  auto &arena     = h.ctx.arena;
  const auto dims = h.ctx.core.dims();
  std::string expected;
  // Match the .vagent stack: children push forward so they pop
  // last-sibling-first — equivalently recurse children in reverse rank
  // order, node before its descendants.
  std::function<void(CellRef)> walk = [&](CellRef cell) {
    const auto kind = arena.textOf(cell);
    const auto nm   = arena.linked(cell, dims.name, DimVector::POS);
    // is_decl accepts exactly the 19 decl.* tags — the "decl." prefix is
    // their shared discriminator in kR1AstKinds.
    if (kind.rfind("decl.", 0) == 0) {
      expected += std::string(kind);
      if (nm) {
        expected += ":";
        expected += arena.textOf(*nm);
      }
      expected += ",";
    }
    std::vector<CellRef> kids;
    for (auto c = arena.linked(cell, dims.grab, DimVector::POS); c;
         c      = arena.linked(*c, dims.step, DimVector::POS))
      kids.push_back(*c);
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) walk(*it);
  };
  walk(astRoot);

  const auto dim = h.ctx.core.findOrMintDimension("d.r1ast");
  ASSERT_TRUE(h.ctx.core.setLink(image->agentCell, dim, DimVector::POS, astRoot)
                  .has_value());

  const auto outcome = exec(h.execution("Probe"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());
  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "out", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, dims.values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), expected);
  EXPECT_NE(expected.find("decl.agent:A"), std::string::npos);
  EXPECT_NE(expected.find("decl.handler:Tick"), std::string::npos);
  EXPECT_NE(expected.find("decl.event:Tick"), std::string::npos);
  EXPECT_NE(expected.find("decl.predicate:weather"), std::string::npos);
}

TEST(VagentExecutorTest, ResolveIdentsPass) {
  ExecutorHarness h;
  VagentExecutor exec;

  // A program whose identifiers exercise the resolve slice: the on-Tick
  // trigger (a +d.vars sub-AST) and the adopt Work() call callee (an
  // ident child of the call node). "Tick" is named by both the top-level
  // event and the agent's member handler — the collision the symbol
  // table's last-visited-wins ordering must settle.
  auto artifacts =
      compileArtifacts("module demo\n"
                       "event Tick\n"
                       "predicate weather(s: Str)\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  on Tick { adopt Work() }\n"
                       "  plan w for Work { believe weather(\"fog\") }\n"
                       "}\n");
  ASSERT_TRUE(artifacts.has_value());
  auto astRootRes =
      marshalProgramToR1(h.ctx.arena, h.ctx.core, artifacts->program);
  ASSERT_TRUE(astRootRes.has_value());
  const CellRef astRoot = *astRootRes;

  // Resolve slice: walk1 catalogs every decl.* node's name->kind into a
  // cell-rank symbol table (entries chained +d.step, name as cell text,
  // kind under +d.values, prepended so the newest binding is found
  // first); walk2 re-walks the full field-faithful tree and, for each
  // ident node, looks its +d.name up in the table — emitting
  // name=boundKind or name=MISS. Cell ranks stand in for a Map because
  // #MAP_GET's Opt<any> faults on unwrap in this executor path.
  const auto image = h.lower(
      "module resolve\n"
      "import std:meta\n"
      "import std:zigzag as zz\n"
      "event Probe\n"
      "agent R {\n"
      "  var out: Str := \"\"\n"
      "  var bottom: Cell := agent_cell()\n"
      "  var top: Cell := agent_cell()\n"
      "  var node: Cell := agent_cell()\n"
      "  var ac: Opt<Cell> := none\n"
      "  var ck: Opt<Cell> := none\n"
      "  var child: Cell := agent_cell()\n"
      "  var sn: Cell := agent_cell()\n"
      "  var root: Cell := agent_cell()\n"
      "  var agentc: Cell := agent_cell()\n"
      "  var nm: Opt<Cell> := none\n"
      "  var kind: Str := \"\"\n"
      "  var dname: Str := \"\"\n"
      "  var isd: Bool := false\n"
      "  var symbot: Cell := agent_cell()\n"
      "  var symhead: Cell := agent_cell()\n"
      "  var e: Cell := agent_cell()\n"
      "  var kc: Cell := agent_cell()\n"
      "  var cur: Cell := agent_cell()\n"
      "  var nxt: Opt<Cell> := none\n"
      "  var kk: Opt<Cell> := none\n"
      "  var kcell: Cell := agent_cell()\n"
      "  var iname: Str := \"\"\n"
      "  var found: Str := \"\"\n"
      "  var cn: Str := \"\"\n"
      "  var ktext: Str := \"\"\n"
      "  var matchf: Bool := false\n"
      "  var isi: Bool := false\n"
      "  var piece: Str := \"\"\n"
      "  var vr: Opt<Cell> := none\n"
      "  var vrec: Cell := agent_cell()\n"
      "  var vv: Opt<Cell> := none\n"
      "  var vc: Cell := agent_cell()\n"
      "  var vnm: Opt<Cell> := none\n"
      "  def is_decl(k: Str): Bool {\n"
      "    if k == \"decl.agent\" then true\n"
      "    else if k == \"decl.event\" then true\n"
      "    else if k == \"decl.record\" then true\n"
      "    else if k == \"decl.predicate\" then true\n"
      "    else if k == \"decl.question\" then true\n"
      "    else if k == \"decl.capacity\" then true\n"
      "    else if k == \"decl.skill\" then true\n"
      "    else if k == \"decl.behavior\" then true\n"
      "    else if k == \"decl.goal\" then true\n"
      "    else if k == \"decl.plan\" then true\n"
      "    else if k == \"decl.fn\" then true\n"
      "    else if k == \"decl.answer\" then true\n"
      "    else if k == \"decl.handler\" then true\n"
      "    else if k == \"decl.field\" then true\n"
      "    else if k == \"decl.uses\" then true\n"
      "    else if k == \"decl.install\" then true\n"
      "    else if k == \"decl.behavioruse\" then true\n"
      "    else if k == \"decl.belief\" then true\n"
      "    else if k == \"decl.lifecycle\" then true\n"
      "    else false\n"
      "  }\n"
      "  on Probe {\n"
      "    agentc := agent_cell()\n"
      "    root := zz.follow(agentc, \"d.r1ast\")!\n"
      "    symbot := zz.make_cell(\"SYMBOT\")\n"
      "    symhead := symbot\n"
      "    bottom := zz.make_cell(\"BOT\")\n"
      "    top := bottom\n"
      "    sn := zz.make_cell(\"stk\")\n"
      "    zz.set_link(sn, \"d.step\", top)\n"
      "    zz.set_link(sn, \"d.values\", root)\n"
      "    top := sn\n"
      "    // WALK 1 — spine DFS; prepend each decl's name->kind entry.\n"
      "    while top != bottom do {\n"
      "      ac := zz.follow(top, \"d.values\")\n"
      "      node := ac!\n"
      "      ac := zz.follow(top, \"d.step\")\n"
      "      top := ac!\n"
      "      kind := zz.text_of(node)\n"
      "      isd := is_decl(kind)\n"
      "      nm := zz.follow(node, \"d.name\")\n"
      "      dname := if nm != none then zz.text_of(nm!) ++ \"\" else \"\"\n"
      "      e := zz.make_cell(dname)\n"
      "      kc := zz.make_cell(kind)\n"
      "      zz.set_link(e, \"d.values\", kc)\n"
      "      zz.set_link(e, \"d.step\", symhead)\n"
      "      symhead := if isd == true then e else symhead\n"
      "      ck := zz.follow(node, \"d.grab\")\n"
      "      while ck != none do {\n"
      "        child := ck!\n"
      "        sn := zz.make_cell(\"stk\")\n"
      "        zz.set_link(sn, \"d.step\", top)\n"
      "        zz.set_link(sn, \"d.values\", child)\n"
      "        top := sn\n"
      "        ck := zz.follow(child, \"d.step\")\n"
      "      }\n"
      "    }\n"
      "    // WALK 2 — full DFS; resolve each ident's name in the table.\n"
      "    sn := zz.make_cell(\"stk\")\n"
      "    zz.set_link(sn, \"d.step\", top)\n"
      "    zz.set_link(sn, \"d.values\", root)\n"
      "    top := sn\n"
      "    while top != bottom do {\n"
      "      ac := zz.follow(top, \"d.values\")\n"
      "      node := ac!\n"
      "      ac := zz.follow(top, \"d.step\")\n"
      "      top := ac!\n"
      "      kind := zz.text_of(node)\n"
      "      nm := zz.follow(node, \"d.name\")\n"
      "      iname := if nm != none then zz.text_of(nm!) ++ \"\" else \"\"\n"
      "      cur := symhead\n"
      "      found := \"\"\n"
      "      while cur != symbot do {\n"
      "        cn := zz.text_of(cur)\n"
      "        matchf := if cn == iname then true else false\n"
      "        kk := zz.follow(cur, \"d.values\")\n"
      "        kcell := kk!\n"
      "        ktext := zz.text_of(kcell)\n"
      "        if matchf == true then {\n"
      "          if found == \"\" then {\n"
      "            found := ktext\n"
      "          }\n"
      "        }\n"
      "        nxt := zz.follow(cur, \"d.step\")\n"
      "        cur := nxt!\n"
      "      }\n"
      "      isi := if kind == \"ident\" then true else false\n"
      "      piece := iname ++ \"=\" ++ (if found == \"\" then \"MISS\" else "
      "found) ++ \",\"\n"
      "      if isi == true then {\n"
      "        out := out ++ piece\n"
      "      }\n"
      "      vr := zz.follow(node, \"d.record-key\")\n"
      "      while vr != none do {\n"
      "        vrec := vr!\n"
      "        vv := zz.follow(vrec, \"d.values\")\n"
      "        vc := vv ?? vrec\n"
      "        vnm := zz.follow(vc, \"d.name\")\n"
      "        sn := zz.make_cell(\"stk\")\n"
      "        zz.set_link(sn, \"d.step\", top)\n"
      "        zz.set_link(sn, \"d.values\", vc)\n"
      "        top := if vnm != none then sn else top\n"
      "        vr := zz.follow(vrec, \"d.record-key\")\n"
      "      }\n"
      "      ck := zz.follow(node, \"d.grab\")\n"
      "      while ck != none do {\n"
      "        child := ck!\n"
      "        sn := zz.make_cell(\"stk\")\n"
      "        zz.set_link(sn, \"d.step\", top)\n"
      "        zz.set_link(sn, \"d.values\", child)\n"
      "        top := sn\n"
      "        ck := zz.follow(child, \"d.step\")\n"
      "      }\n"
      "    }\n"
      "  }\n"
      "}\n");
  ASSERT_TRUE(image);

  auto &arena      = h.ctx.arena;
  const auto &dims = h.ctx.core.dims();
  std::string expected;

  // WALK1 reference: spine DFS collecting decl.* name->kind, last write
  // wins — matching the .vagent prepend + first-match-wins table.
  std::map<std::string, std::string> sym;
  std::function<void(CellRef)> collect = [&](CellRef cell) {
    const auto kind = arena.textOf(cell);
    const auto nm   = arena.linked(cell, dims.name, DimVector::POS);
    if (kind.rfind("decl.", 0) == 0 && nm) sym[arena.textOf(*nm)] = kind;
    std::vector<CellRef> kids;
    for (auto c = arena.linked(cell, dims.grab, DimVector::POS); c;
         c      = arena.linked(*c, dims.step, DimVector::POS))
      kids.push_back(*c);
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) collect(*it);
  };
  collect(astRoot);

  // WALK2 reference: full DFS — spine children last-sibling-first, then
  // vars sub-ASTs in reverse vars-rank order (the proven field-faithful
  // order). Emit name=boundKind|MISS for each ident node.
  std::function<void(CellRef)> resolve = [&](CellRef cell) {
    const auto kind = arena.textOf(cell);
    if (kind == "ident") {
      const auto nm          = arena.linked(cell, dims.name, DimVector::POS);
      const std::string name = nm ? arena.textOf(*nm) : std::string{};
      const auto it          = sym.find(name);
      expected += name + "=" + (it == sym.end() ? "MISS" : it->second) + ",";
    }
    std::vector<CellRef> kids;
    for (auto c = arena.linked(cell, dims.grab, DimVector::POS); c;
         c      = arena.linked(*c, dims.step, DimVector::POS))
      kids.push_back(*c);
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) resolve(*it);
    std::vector<CellRef> varsubs;
    for (auto rec = arena.linked(cell, recordKeyDim(h.ctx.core), DimVector::POS); rec;
         rec      = arena.linked(*rec, recordKeyDim(h.ctx.core), DimVector::POS)) {
      const auto val = arena.linked(*rec, dims.values, DimVector::POS);
      if (val && arena.linked(*val, dims.name, DimVector::POS))
        varsubs.push_back(*val);
    }
    for (auto it = varsubs.rbegin(); it != varsubs.rend(); ++it) resolve(*it);
  };
  resolve(astRoot);

  const auto dim = h.ctx.core.findOrMintDimension("d.r1ast");
  ASSERT_TRUE(h.ctx.core.setLink(image->agentCell, dim, DimVector::POS, astRoot)
                  .has_value());

  const auto outcome = exec(h.execution("Probe"), h.ctx);
  ASSERT_TRUE(outcome) << static_cast<int>(outcome.error());
  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "out", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, dims.values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), expected);
  // The trigger ident resolves through the +d.vars sub-AST walk, and the
  // call callee through the spine. Pin the collision outcome: "Tick"
  // binds the top-level event (visited after the member handler), not
  // decl.handler — and "Work" binds the goal.
  EXPECT_NE(expected.find("Tick=decl.event"), std::string::npos) << expected;
  EXPECT_NE(expected.find("Work=decl.goal"), std::string::npos) << expected;
}

TEST(VagentExecutorTest, VagentWritesVarsRecordsOntoAstNode) {
  ExecutorHarness h;
  VagentExecutor exec;

  // Marshal a small expression so there is a real AST node to annotate.
  auto exprRes = Parser("1 + 2").parseExpression();
  ASSERT_TRUE(exprRes.has_value());
  auto astRootRes = marshalAstToR1(h.ctx.arena, h.ctx.core, **exprRes);
  ASSERT_TRUE(astRootRes.has_value());
  const CellRef astRoot = *astRootRes;

  // The write counterpart of the reader: .vagent mints vars records —
  // record text = key, +d.values -> value cell — and appends each onto
  // the node's +d.record-key rank by walking to the tail and linking
  // tail.d.record-key -> record, exactly as C++ varsRecord(mint) does. Records
  // carry no +d.owner, so they are unscoped and match any owner on read.
  const auto image = h.lower("module writer\n"
                             "import std:meta\n"
                             "import std:zigzag as zz\n"
                             "event Probe\n"
                             "agent W {\n"
                             "  var node: Cell := agent_cell()\n"
                             "  var agentc: Cell := agent_cell()\n"
                             "  var rec: Cell := agent_cell()\n"
                             "  var val: Cell := agent_cell()\n"
                             "  var tail: Cell := agent_cell()\n"
                             "  var vr: Opt<Cell> := none\n"
                             "  on Probe {\n"
                             "    agentc := agent_cell()\n"
                             "    node := zz.follow(agentc, \"d.r1ast\")!\n"
                             "    rec := zz.make_cell(\"annot\")\n"
                             "    val := zz.make_cell(\"resolved:Int\")\n"
                             "    zz.set_link(rec, \"d.values\", val)\n"
                             "    tail := node\n"
                             "    vr := zz.follow(node, \"d.record-key\")\n"
                             "    while vr != none do {\n"
                             "      tail := vr!\n"
                             "      vr := zz.follow(vr!, \"d.record-key\")\n"
                             "    }\n"
                             "    zz.set_link(tail, \"d.record-key\", rec)\n"
                             "    rec := zz.make_cell(\"note\")\n"
                             "    val := zz.make_cell(\"beta\")\n"
                             "    zz.set_link(rec, \"d.values\", val)\n"
                             "    tail := node\n"
                             "    vr := zz.follow(node, \"d.record-key\")\n"
                             "    while vr != none do {\n"
                             "      tail := vr!\n"
                             "      vr := zz.follow(vr!, \"d.record-key\")\n"
                             "    }\n"
                             "    zz.set_link(tail, \"d.record-key\", rec)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);

  const auto dim = h.ctx.core.findOrMintDimension("d.r1ast");
  ASSERT_TRUE(h.ctx.core.setLink(image->agentCell, dim, DimVector::POS, astRoot)
                  .has_value());
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));

  // C++ reads the records back through the same varsRecord path the real
  // passes use — proving .vagent-authored annotations are indistinguishable
  // from marshal-time ones.
  auto &arena      = h.ctx.arena;
  const auto &dims = h.ctx.core.dims();
  const auto rec1  = varsRecord(arena, h.ctx.core, astRoot, "annot", false);
  ASSERT_TRUE(rec1);
  const auto v1 = arena.linked(*rec1, dims.values, DimVector::POS);
  ASSERT_TRUE(v1);
  EXPECT_EQ(arena.textOf(*v1), "resolved:Int");
  const auto rec2 = varsRecord(arena, h.ctx.core, astRoot, "note", false);
  ASSERT_TRUE(rec2);
  const auto v2 = arena.linked(*rec2, dims.values, DimVector::POS);
  ASSERT_TRUE(v2);
  EXPECT_EQ(arena.textOf(*v2), "beta");
  // The pre-existing marshal records must still resolve alongside the
  // appended ones — rank order is append-only, keys stay unique.
  EXPECT_TRUE(
      varsRecord(arena, h.ctx.core, astRoot, "line", false).has_value());
}

TEST(VagentExecutorTest, R1AccessorsViaMemberDefs) {
  ExecutorHarness h;
  VagentExecutor exec;

  auto exprRes = Parser("for i in xs do i").parseExpression();
  ASSERT_TRUE(exprRes.has_value());
  auto astRootRes = marshalAstToR1(h.ctx.arena, h.ctx.core, **exprRes);
  ASSERT_TRUE(astRootRes.has_value());
  const CellRef astRoot = *astRootRes;

  // The ast.vagent access layer as member defs: each wraps one zz.* op and
  // returns a single value, so the on-clause orchestrates traversal while
  // defs own field access. This is the shape every migrated pass takes —
  // on->def->zz.* composition over the R1 cell schema.
  const auto image = h.lower(
      "module reader\n"
      "import std:meta\n"
      "import std:zigzag as zz\n"
      "event Probe\n"
      "agent R {\n"
      "  var vout: Str := \"\"\n"
      "  var root: Cell := agent_cell()\n"
      "  var agentc: Cell := agent_cell()\n"
      "  var vr: Opt<Cell> := none\n"
      "  var vrec: Cell := agent_cell()\n"
      "  var vv: Opt<Cell> := none\n"
      "  var vc: Cell := agent_cell()\n"
      "  var iv: Opt<Int> := none\n"
      "  var seg: Str := \"\"\n"
      "  def kind_of(c: Cell): Str { zz.text_of(c) }\n"
      "  def name_of(c: Cell): Opt<Cell> { zz.follow(c, \"d.name\") }\n"
      "  def dval_of(c: Cell): Opt<Cell> { zz.follow(c, \"d.values\") }\n"
      "  def varr_of(c: Cell): Opt<Cell> { zz.follow(c, \"d.record-key\") }\n"
      "  def ival_of(c: Cell): Opt<Int> { zz.int_of(c) }\n"
      "  on Probe {\n"
      "    agentc := agent_cell()\n"
      "    root := zz.follow(agentc, \"d.r1ast\")!\n"
      "    vout := vout ++ kind_of(root)\n"
      "    vr := varr_of(root)\n"
      "    while vr != none do {\n"
      "      vrec := vr!\n"
      "      vv := dval_of(vrec)\n"
      "      vc := vv ?? root\n"
      "      iv := ival_of(vc)\n"
      "      seg := if iv != none then \"int:\" ++ int_to_str(iv!) else "
      "\"text:\" ++ kind_of(vc)\n"
      "      vout := vout ++ kind_of(vrec) ++ \"=\" ++ seg ++ \",\"\n"
      "      vr := varr_of(vrec)\n"
      "    }\n"
      "  }\n"
      "}");
  ASSERT_TRUE(image);

  const auto dim = h.ctx.core.findOrMintDimension("d.r1ast");
  ASSERT_TRUE(h.ctx.core.setLink(image->agentCell, dim, DimVector::POS, astRoot)
                  .has_value());
  ASSERT_TRUE(exec(h.execution("Probe"), h.ctx));

  auto &arena      = h.ctx.arena;
  const auto &dims = h.ctx.core.dims();
  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "vout", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, dims.values, DimVector::POS);
  ASSERT_TRUE(val);
  // kind_of(root)="for", then the vars rank via the defs — same records
  // R1ReaderDumpsVarsRecords reads inline, now through member defs.
  EXPECT_EQ(arena.textOf(*val), "forline=int:1,col=int:1,binding=text:i,");
}

TEST(VagentExecutorTest, AstVocabularyValidationPass) {
  ExecutorHarness h;
  VagentExecutor exec;

  // A real program AST plus the canonical kind vocabulary filed on the
  // program root's +d.ast.kinds rank by ensureR1AstVocabulary — the same
  // cell structures the ast pass validates against.
  auto artifacts = compileArtifacts("module demo\n"
                                    "event Tick\n"
                                    "predicate weather(s: Str)\n"
                                    "agent A { on Tick { } }\n");
  ASSERT_TRUE(artifacts.has_value());
  auto astRootRes =
      marshalProgramToR1(h.ctx.arena, h.ctx.core, artifacts->program);
  ASSERT_TRUE(astRootRes.has_value());
  const CellRef astRoot = *astRootRes;
  ensureR1AstVocabulary(h.ctx.arena, h.ctx.core, astRoot);

  auto &arena      = h.ctx.arena;
  const auto &dims = h.ctx.core.dims();

  // Splice a bogus-kind leaf onto the program's child spine so the
  // validator must report a MISS, not merely echo known tags.
  CellRef lastKid = astRoot;
  bool hasKid     = false;
  for (auto c = arena.linked(astRoot, dims.grab, DimVector::POS); c;
       c      = arena.linked(*c, dims.step, DimVector::POS)) {
    lastKid = *c;
    hasKid  = true;
  }
  const auto bogus = arena.makeCell("zzz.bogus");
  if (hasKid)
    zigzag::expectWritten(
        arena.link(lastKid, dims.step, DimVector::POS, bogus));
  else
    zigzag::expectWritten(
        arena.link(astRoot, dims.grab, DimVector::POS, bogus));

  // The ast pass: iterative DFS over the child spine; for each node,
  // membership-test its kind tag against the +d.ast.kinds vocabulary
  // rank (exact text match — every AST node kind is a canonical tag).
  const auto image =
      h.lower("module validator\n"
              "import std:meta\n"
              "import std:zigzag as zz\n"
              "event Probe\n"
              "agent V {\n"
              "  var out: Str := \"\"\n"
              "  var bottom: Cell := agent_cell()\n"
              "  var top: Cell := agent_cell()\n"
              "  var node: Cell := agent_cell()\n"
              "  var ac: Opt<Cell> := none\n"
              "  var ck: Opt<Cell> := none\n"
              "  var child: Cell := agent_cell()\n"
              "  var sn: Cell := agent_cell()\n"
              "  var root: Cell := agent_cell()\n"
              "  var agentc: Cell := agent_cell()\n"
              "  var kind: Str := \"\"\n"
              "  var verdict: Str := \"\"\n"
              "  var vk: Opt<Cell> := none\n"
              "  var vc2: Cell := agent_cell()\n"
              "  var hits: Int := 0\n"
              "  var inc: Int := 0\n"
              "  var t2: Str := \"\"\n"
              "  on Probe {\n"
              "    agentc := agent_cell()\n"
              "    root := zz.follow(agentc, \"d.r1ast\")!\n"
              "    bottom := zz.make_cell(\"BOT\")\n"
              "    top := bottom\n"
              "    sn := zz.make_cell(\"stk\")\n"
              "    zz.set_link(sn, \"d.step\", top)\n"
              "    zz.set_link(sn, \"d.values\", root)\n"
              "    top := sn\n"
              "    while top != bottom do {\n"
              "      ac := zz.follow(top, \"d.values\")\n"
              "      node := ac!\n"
              "      ac := zz.follow(top, \"d.step\")\n"
              "      top := ac!\n"
              "      kind := zz.text_of(node)\n"
              "      hits := 0\n"
              "      vk := zz.follow(root, \"d.ast.kinds\")\n"
              "      while vk != none do {\n"
              "        vc2 := vk!\n"
              "        t2 := zz.text_of(vc2)\n"
              "        inc := if t2 == kind then 1 else 0\n"
              "        hits := hits + inc\n"
              "        vk := zz.follow(vc2, \"d.ast.kinds\")\n"
              "      }\n"
              "      verdict := if hits > 0 then \"ok\" else \"MISS\"\n"
              "      out := out ++ kind ++ \":\" ++ verdict ++ \",\"\n"
              "      ck := zz.follow(node, \"d.grab\")\n"
              "      while ck != none do {\n"
              "        child := ck!\n"
              "        sn := zz.make_cell(\"stk\")\n"
              "        zz.set_link(sn, \"d.step\", top)\n"
              "        zz.set_link(sn, \"d.values\", child)\n"
              "        top := sn\n"
              "        ck := zz.follow(child, \"d.step\")\n"
              "      }\n"
              "    }\n"
              "  }\n"
              "}");
  ASSERT_TRUE(image);

  const auto dim = h.ctx.core.findOrMintDimension("d.r1ast");
  ASSERT_TRUE(h.ctx.core.setLink(image->agentCell, dim, DimVector::POS, astRoot)
                  .has_value());

  // C++ reference: identical preorder walk, membership = kind tag present
  // in the filed vocab rank — the same check the .vagent rank walk runs.
  std::function<std::string(CellRef)> dump = [&](CellRef cell) -> std::string {
    const std::string kind = arena.textOf(cell);
    const bool known = std::find(std::begin(kR1AstKinds), std::end(kR1AstKinds),
                                 kind) != std::end(kR1AstKinds);
    std::string s    = kind + (known ? ":ok," : ":MISS,");
    std::vector<CellRef> kids;
    for (auto c = arena.linked(cell, dims.grab, DimVector::POS); c;
         c      = arena.linked(*c, dims.step, DimVector::POS))
      kids.push_back(*c);
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) s += dump(*it);
    return s;
  };
  const std::string expected = dump(astRoot);
  EXPECT_NE(expected.find("zzz.bogus:MISS,"), std::string::npos);

  const auto outcome = exec(h.execution("Probe"), h.ctx);
  ASSERT_TRUE(outcome);
  EXPECT_EQ(*outcome, "ok");

  const auto rec =
      varsRecord(arena, h.ctx.core, image->agentCell, "out", false);
  ASSERT_TRUE(rec);
  const auto val = arena.linked(*rec, dims.values, DimVector::POS);
  ASSERT_TRUE(val);
  EXPECT_EQ(arena.textOf(*val), expected);
}

TEST(VagentExecutorTest, StdMetaHostVerbsExecuteAndDrainPendingRegisters) {
  ExecutorHarness h;
  VagentExecutor exec{[](std::string_view key) -> std::optional<std::int64_t> {
    if (key == "vagent.max_register_ops") return 512;
    if (key == "vagent.max_pending_registers") return 64;
    if (key == "vagent.max_registered_heads") return 256;
    if (key == "vagent.max_register_replay_failures") return 1;
    return std::nullopt;
  }};
  auto &arena = h.ctx.arena;

  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Probe { h: Cell }\n"
                             "agent A {\n"
                             "  var reg_turn: Str := \"\"\n"
                             "  var valid_turn: Bool := false\n"
                             "  on Probe as ev {\n"
                             "    let d := dim_named(\"d.step\")\n"
                             "    valid_turn := validate(ev.h)\n"
                             "    let reg := register(ev.h)\n"
                             "    reg_turn := registration(ev.h)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);

  // Mint a valid fragment head with entry, descriptor, recipe, refs
  const auto retOp     = h.ctx.vm.mintOpcode(OpcodeKind::Return);
  const auto head      = arena.makeCell();
  const auto entryDim  = h.ctx.core.findOrMintDimension("d.entry");
  const auto refsDim   = h.ctx.core.findOrMintDimension("d.refs");
  const auto refDim    = h.ctx.core.findOrMintDimension("d.ref");
  const auto relocDim  = h.ctx.core.findOrMintDimension("d.mesh.relocation");
  const auto recipeDim = h.ctx.core.findOrMintDimension("d.recipe");
  const auto nameDim   = h.ctx.core.dims().name;

  zigzag::expectWritten(arena.link(head, entryDim, DimVector::POS, retOp));
  zigzag::expectWritten(arena.link(head, nameDim, DimVector::POS,
                                   arena.makeCell("src:test_frag")));

  const auto desc = arena.makeCell();
  zigzag::expectWritten(
      arena.link(head, h.ctx.core.dims().values, DimVector::POS, desc));
  // The result record hangs on its own descriptor dimension, its type on
  // +d.name.
  const auto resCell = arena.makeCell();
  zigzag::expectWritten(
      arena.link(resCell, nameDim, DimVector::POS, arena.makeCell("()")));
  zigzag::expectWritten(arena.link(desc, h.ctx.core.dims().fragmentResult,
                                   DimVector::POS, resCell));

  const auto litRec = arena.makeScalarCell(static_cast<std::int64_t>(retOp));
  zigzag::expectWritten(arena.link(head, recipeDim, DimVector::POS, litRec));

  const auto refRec = arena.makeCell();
  zigzag::expectWritten(arena.link(refRec, refDim, DimVector::POS, litRec));
  zigzag::expectWritten(
      arena.link(litRec, relocDim, DimVector::POS, arena.makeCell("cell")));
  zigzag::expectWritten(arena.link(head, refsDim, DimVector::POS, refRec));

  // Deliver Probe event carrying a reference to head as parameter 'h'
  const auto term = recordOf(
      h.ctx, "Probe",
      {{"h", zigzag::vortex::makeReferenceCell(
                 arena, zigzag::vortex::CellReference{head})}});

  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "Probe",
                        .payloadCell = term});

  ASSERT_TRUE(exec(h.execution(), h.ctx));

  // Inside the turn, registration(h) was "pending"
  const auto regRec =
      varsRecord(arena, h.ctx.core, image->agentCell, "reg_turn", false);
  ASSERT_TRUE(regRec);
  const auto regVal =
      arena.linked(*regRec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(regVal);
  EXPECT_EQ(arena.textOf(*regVal), "pending");

  // Post-commit drainPendingRegisters() transitioned registration(head) to
  // "committed"
  const auto binds =
      mintMetaBindSet(arena, h.ctx.core, image->programRoot, image->agentCell);
  ASSERT_TRUE(binds.has_value());
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);
  EXPECT_EQ(meta.registration(head), "committed");
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StdMetaGraftAndLearnWhereExecuteInTurn) {
  ExecutorHarness h;
  VagentExecutor exec;
  auto &arena = h.ctx.arena;

  const auto image = h.lower("module demo\n"
                             "import std:meta\n"
                             "event Poke { c: Cell }\n"
                             "goal Guard() perform\n"
                             "plan cautious for Guard() {\n"
                             "  emit Poke{c: make_cell(0)}\n"
                             "}\n"
                             "agent A {\n"
                             "  on Poke as ev {\n"
                             "    let p := plan_named(\"cautious\")\n"
                             "    let b := as_body(code\"()\")\n"
                             "    let ac := agent_cell()\n"
                             "    let v := var_of(ac, \"$turn\")\n"
                             "    graft_where(p!, code\"true\")\n"
                             "    learn_where(p!, code\"true\")\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);

  // Mint a named clause for graft_where / learn_where
  const auto clause = arena.makeCell();
  zigzag::expectWritten(arena.link(clause, h.ctx.core.dims().name,
                                   DimVector::POS,
                                   arena.makeCell("demo:clause1")));

  // Deliver Poke with c = clause
  const auto term  = arena.makeCell("Poke");
  const auto field = arena.makeScalarCell(static_cast<std::int64_t>(clause));
  zigzag::expectWritten(arena.link(field, h.ctx.core.dims().name,
                                   DimVector::POS, arena.makeCell("c")));
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, term, h.ctx.core.dims().step),
                 h.ctx.core.dims().step, DimVector::POS, field));

  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "Poke",
                        .payloadCell = term});

  ASSERT_TRUE(exec(h.execution(), h.ctx));
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedCompilerBehaviorWalksAllEightStages) {
  ExecutorHarness h;
  VagentExecutor exec;
  auto &arena = h.ctx.arena;

  // The real staged pipeline: compiler.vagent's StagedCompiler plus
  // all eight pass modules lowered as separate modules into one arena.
  // Member sequences follow lower order — Host is 1, then Lexer
  // through FragmentAssembler are 2..9.
  const auto readStdlib = [](std::string_view name) {
    std::ifstream input(std::string{"apps/common/xanadu/vagent/stdlib/"} +
                        std::string{name});
    EXPECT_TRUE(input.is_open()) << name;
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  auto image = h.lower(readStdlib("compiler.vagent") +
                       "agent Host { behavior StagedCompiler }\n");
  ASSERT_TRUE(image);
  const CellRef host                                         = image->agents[0];
  const std::vector<std::pair<int, std::string>> passModules = {
      {2, "lexer.vagent"},  {3, "parser.vagent"},  {4, "resolve.vagent"},
      {5, "expand.vagent"}, {6, "checker.vagent"}, {7, "emitter.vagent"},
      {8, "decls.vagent"},  {9, "fragment.vagent"}};
  std::vector<CellRef> passAgents;
  for (const auto &[seq, file] : passModules) {
    auto pass = h.lower(readStdlib(file));
    ASSERT_TRUE(pass) << file;
    ASSERT_EQ(pass->agents.size(), 1u) << file;
    passAgents.push_back(pass->agents[0]);
  }

  const auto routeDeliver = [&](CellRef from) {
    const auto outbox =
        VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, from);
    for (const auto &e : outbox) {
      const auto deliveries =
          VagentExecutor::route(h.ctx.arena, h.ctx.core, h.ctx.core.home(), e);
      for (const auto &d : deliveries) exec.deliver(h.ctx.arena, h.ctx.core, d);
    }
  };

  // A delivered CompileRequested carries `text` as a labelled term
  // argument — the mounted clause emits the lex StageRequest, then each
  // pass agent's StageCompleted drives the orchestrator's next request,
  // one turn per hop.
  xanadu::vagent::TermBuilder builder{h.ctx.core, "CompileRequested"};
  builder.field("text",
                arena.makeCell("agent A { let x := -1 + 2 cells\"d.step\" }"));
  const auto term = builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));

  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx)) << "host turn " << i;
  }

  // The assemble StageCompleted closes the walk. drainOutbox is
  // reads-only (§3.7 — entries stay, the host binding dedups by id),
  // so the host's rank accumulates every emit the walk produced: eight
  // StageRequests plus the closing CompileCompleted. A broken chain
  // link would leave fewer than nine.
  const auto outbox     = VagentExecutor::drainOutbox(arena, h.ctx.core, host);
  std::size_t requests  = 0;
  std::size_t completed = 0;
  CellRef completedPayload = zigzag::noCell;
  for (const auto &e : outbox) {
    if (e.payload == "StageRequest") ++requests;
    if (e.payload == "CompileCompleted") {
      ++completed;
      completedPayload = e.payloadCell;
    }
  }
  EXPECT_EQ(requests, 8u);
  EXPECT_EQ(completed, 1u);
  // CompileCompleted.image carries the assembled frag manifest — the
  // assemble product's serialization, not a placeholder literal.
  // Event fields marshal as labelled term arguments.
  {
    std::string imageText;
    if (const auto image =
            xanadu::vagent::termField(h.ctx.core, completedPayload, "image"))
      imageText = arena.textOf(*image);
    EXPECT_EQ(imageText, "frag\t0\tdecl.agent\tA\t-\ntok\tOpenBrace\t{\n"
                         "stmt\tlet\tlet\t1\tx\t0\t:= - 1 + 2 d.step\n"
                         "tok\tAssign\t:=\n"
                         "op\t6\t#NEG\t-\ntok\tInteger\t1\nop\t0\t#ADD\t+\n"
                         "tok\tInteger\t2\ntok\tCellsPath\td.step\n"
                         "tok\tCloseBrace\t}\nimage\t1\n");
  }
  const auto readStr = [&](CellRef agent, std::string_view name) {
    const auto rec = varsRecord(h.ctx.arena, h.ctx.core, agent, name, false);
    if (!rec) return std::string{"<no-record>"};
    const auto val =
        h.ctx.arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? std::string{h.ctx.arena.textOf(*val)} : std::string{"<none>"};
  };
  // The lex stage produced the real serialized token stream for
  // `agent A { let x := -1 + 2 cells"d.step" }` — decl keyword,
  // identifier, braces, a let statement (Keyword + Identifier +
  // Assign), a unary Minus, integers, a Plus operator, and a
  // cells-path pair — proof the Opt<Cell> product crossed all eight
  // hops intact.
  EXPECT_EQ(readStr(passAgents[0], "lex_product_text"),
            "Keyword\tagent\nIdentifier\tA\nOpenBrace\t{\nKeyword\tlet\n"
            "Identifier\tx\nAssign\t:=\nMinus\t-\nInteger\t1\nPlus\t+\n"
            "Integer\t2\nIdentifier\tcells\nString\t\"d.step\"\n"
            "CloseBrace\t}\n");
  // The parse stage emitted the decl record, a stmt head record for
  // `let` (statement keyword, not a decl keyword), and tok lines for
  // every other token — brace nesting preserved throughout.
  EXPECT_EQ(readStr(passAgents[1], "parse_product_text"),
            "decl\tagent\tA\t0\ntok\tOpenBrace\t{\nstmt\tlet\tlet\t1\tx\n"
            "tok\tAssign\t:=\ntok\tMinus\t-\n"
            "tok\tInteger\t1\ntok\tPlus\t+\ntok\tInteger\t2\n"
            "tok\tIdentifier\tcells\ntok\tString\t\"d.step\"\n"
            "tok\tCloseBrace\t}\n");
  // The resolve stage turned the decl record into a name-keyed symbol
  // line — depth carried through — and passed the tok lines through.
  EXPECT_EQ(readStr(passAgents[2], "resolve_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\nstmt\tlet\tlet\t1\tx\n"
            "tok\tAssign\t:=\ntok\tMinus\t-\n"
            "tok\tInteger\t1\ntok\tPlus\t+\ntok\tInteger\t2\n"
            "tok\tIdentifier\tcells\ntok\tString\t\"d.step\"\n"
            "tok\tCloseBrace\t}\n");
  // The expand stage collapsed the adjacent cells+String pair into a
  // desugared CellsPath line and passed everything else through.
  EXPECT_EQ(readStr(passAgents[3], "expand_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\nstmt\tlet\tlet\t1\tx\n"
            "tok\tAssign\t:=\ntok\tMinus\t-\n"
            "tok\tInteger\t1\ntok\tPlus\t+\ntok\tInteger\t2\n"
            "tok\tCellsPath\td.step\ntok\tCloseBrace\t}\n");
  // The check stage's structural validation found nothing to flag —
  // balanced brackets, no meta-reserved decl names — so the stream
  // passes through byte-identical.
  EXPECT_EQ(readStr(passAgents[4], "check_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\nstmt\tlet\tlet\t1\tx\n"
            "tok\tAssign\t:=\ntok\tMinus\t-\n"
            "tok\tInteger\t1\ntok\tPlus\t+\ntok\tInteger\t2\n"
            "tok\tCellsPath\td.step\ntok\tCloseBrace\t}\n");
  // The emit stage disambiguated both minus positions: `-` after `:=`
  // is operand-expected → #NEG (ordinal 6), `+` after `2` → #ADD
  // (ordinal 0); every other line passes through.
  EXPECT_EQ(readStr(passAgents[5], "emit_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\nstmt\tlet\tlet\t1\tx\n"
            "tok\tAssign\t:=\nop\t6\t#NEG\t-\n"
            "tok\tInteger\t1\nop\t0\t#ADD\t+\ntok\tInteger\t2\n"
            "tok\tCellsPath\td.step\ntok\tCloseBrace\t}\n");
  // The lower stage adjudicated the sym record: `agent` canonicalizes
  // to decl.agent, disposition "lower" rewrites it to a decl record;
  // op/CellsPath/tok lines pass through untouched.
  EXPECT_EQ(readStr(passAgents[6], "lower_product_text"),
            "decl\tdecl.agent\tA\t0\ntok\tOpenBrace\t{\nstmt\tlet\tlet\t1\tx\n"
            "tok\tAssign\t:=\nop\t6\t#NEG\t-\n"
            "tok\tInteger\t1\nop\t0\t#ADD\t+\ntok\tInteger\t2\n"
            "tok\tCellsPath\td.step\ntok\tCloseBrace\t}\n");
  // The assemble stage numbered the decl record into a frag manifest —
  // top-level decls parent to "-" — stamped the stmt record with its
  // enclosing frag ordinal and lowered body text, and appended the
  // image-count trailer; every other record passes.
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "frag\t0\tdecl.agent\tA\t-\ntok\tOpenBrace\t{\n"
            "stmt\tlet\tlet\t1\tx\t0\t:= - 1 + 2 d.step\n"
            "tok\tAssign\t:=\n"
            "op\t6\t#NEG\t-\ntok\tInteger\t1\nop\t0\t#ADD\t+\n"
            "tok\tInteger\t2\ntok\tCellsPath\td.step\n"
            "tok\tCloseBrace\t}\nimage\t1\n");
  // The C++ interpretation half consumes the same image: the stmt's
  // extent parses to (-1) + (2 cells"d.step") — #NEG binds tightest,
  // #ADD splits the operands, and the CellsPath postfix attaches to 2.
  {
    const auto manifest =
        parseStagedManifest(readStr(passAgents[7], "assemble_product_text"));
    ASSERT_TRUE(manifest) << manifest.error();
    ASSERT_EQ(manifest->stmts.size(), 1u);
    const auto [lo, hi] = stmtExtent(*manifest, manifest->stmts[0]);
    const auto p        = parseExpression(exprTokens(*manifest, lo, hi));
    ASSERT_EQ(p.root.kind, ManifestExprKind::Binary);
    EXPECT_EQ(p.root.op, "#ADD");
    ASSERT_EQ(p.root.args.size(), 2u);
    EXPECT_EQ(p.root.args[0].kind, ManifestExprKind::Unary);
    EXPECT_EQ(p.root.args[0].op, "#NEG");
    EXPECT_EQ(p.root.args[1].kind, ManifestExprKind::Access);
    EXPECT_EQ(p.root.args[1].text, "d.step");
    ASSERT_EQ(p.root.args[1].args.size(), 1u);
    EXPECT_EQ(p.root.args[1].args[0].text, "2");
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // A second compile walks the same eight stages with a source that
  // trips two checker findings: `make_cell` is a meta-reserved name
  // (checker.cpp's shadow refusal) and the unclosed `{` leaves the
  // shared bracket depth at 1. The orchestrator resets per
  // CompileRequested, so the walk repeats identically.
  xanadu::vagent::TermBuilder term2Builder{h.ctx.core, "CompileRequested"};
  term2Builder.field("text", arena.makeCell("agent make_cell {"));
  const auto term2 = term2Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term2});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "second-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "second-walk host turn " << i;
  }
  // err records interleave with the passthrough stream: the sym line
  // keeps its payload, the finding follows it, and the EOF depth
  // residue renders through int_to_str.
  EXPECT_EQ(readStr(passAgents[4], "check_product_text"),
            "sym\tmake_cell\tagent\t0\nerr\tmeta_reserved\tmake_cell\n"
            "tok\tOpenBrace\t{\nerr\tunbalanced_depth\t1\n");
  // The checker reported its verdict on the StageCompleted stage
  // field — "check-failed" — so the orchestrator refused at the check
  // hop: emit/lower/assemble never ran (their audit vars still hold
  // walk one's products) and the outbox gained exactly one
  // CompileRefused on top of walk one's eight requests + completion.
  {
    const auto outbox2 = VagentExecutor::drainOutbox(arena, h.ctx.core, host);
    std::size_t requests2 = 0;
    std::size_t refused   = 0;
    for (const auto &e : outbox2) {
      if (e.payload == "StageRequest") ++requests2;
      if (e.payload == "CompileRefused") ++refused;
    }
    EXPECT_EQ(requests2, 13u);
    EXPECT_EQ(refused, 1u);
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // A third compile walks the same eight stages with a nested `var`
  // declaration — `var` is a decl keyword, so the parser emits a
  // second decl record inside the agent body (plus a sig record for
  // its `: Int` tail), resolve keys a second sym, the lowerer
  // canonicalizes it to decl.field, and the assembler numbers two
  // frags under image\t2.
  xanadu::vagent::TermBuilder term3Builder{h.ctx.core, "CompileRequested"};
  term3Builder.field("text", arena.makeCell("agent A { var x: Int }"));
  const auto term3 = term3Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term3});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "third-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "third-walk host turn " << i;
  }
  // `var x: Int`'s type tail is signature material: sig_scan consumes
  // the Colon/Identifier toks into a sig record instead of leaving
  // them as body tokens.
  EXPECT_EQ(readStr(passAgents[1], "parse_product_text"),
            "decl\tagent\tA\t0\ntok\tOpenBrace\t{\ndecl\tvar\tx\t1\n"
            "sig\tvar\tx\t1\t: Int\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[2], "resolve_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\nsym\tx\tvar\t1\n"
            "sig\tvar\tx\t1\t: Int\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[6], "lower_product_text"),
            "decl\tdecl.agent\tA\t0\ntok\tOpenBrace\t{\n"
            "decl\tdecl.field\tx\t1\nsig\tvar\tx\t1\t: Int\n"
            "tok\tCloseBrace\t}\n");
  // `var x` sits at brace depth 1 inside agent A's body — the
  // assembler's parentage reconstruction links frag 1 to frag 0, and
  // the sig record's owner is frag 1 itself (pending at sig time).
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "frag\t0\tdecl.agent\tA\t-\ntok\tOpenBrace\t{\n"
            "frag\t1\tdecl.field\tx\t0\nsig\tvar\tx\t1\t: Int\t1\n"
            "tok\tCloseBrace\t}\nimage\t2\n");
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // A fourth compile walks the same eight stages with a mismatched
  // bracket pair — `)` closes the paren depth while only the brace
  // depth is open. The packed per-kind counters catch what the old
  // shared counter missed: unbalanced_close on the `)` line, and the
  // `{`/`}` pair still balances so no EOF residue.
  xanadu::vagent::TermBuilder term4Builder{h.ctx.core, "CompileRequested"};
  term4Builder.field("text", arena.makeCell("agent A { ) }"));
  const auto term4 = term4Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term4});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "fourth-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "fourth-walk host turn " << i;
  }
  EXPECT_EQ(readStr(passAgents[4], "check_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\ntok\tCloseParen\t)\n"
            "err\tunbalanced_close\tCloseParen\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // A fifth compile walks the same eight stages with a multi-line
  // source — the first walk to exercise Newline tokens, statement-head
  // records, and a decl brace on the line after its header. `agent A`
  // ends its line before `{`, so the assembler's pending marker must
  // survive the intervening Newline tok or frag 1 loses its parent.
  // (Kept small: the lexer spends ~4 member calls per token against
  // the ~55-per-turn budget, so a richer multi-line source would fault
  // the lex stage itself.)
  xanadu::vagent::TermBuilder term5Builder{h.ctx.core, "CompileRequested"};
  term5Builder.field("text", arena.makeCell("agent A\n{\nlet x\nvar y\n}"));
  const auto term5 = term5Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term5});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "fifth-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "fifth-walk host turn " << i;
  }
  // `let` became a stmt head record at depth 1; every source newline
  // is a tok\tNewline record (the lexer emits Newline as a bare
  // "Newline\t" line so no phantom blanks reach the parser).
  EXPECT_EQ(readStr(passAgents[1], "parse_product_text"),
            "decl\tagent\tA\t0\ntok\tNewline\t\ntok\tOpenBrace\t{\n"
            "tok\tNewline\t\nstmt\tlet\tlet\t1\tx\n"
            "tok\tNewline\t\ndecl\tvar\ty\t1\ntok\tNewline\t\n"
            "tok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[2], "resolve_product_text"),
            "sym\tA\tagent\t0\ntok\tNewline\t\ntok\tOpenBrace\t{\n"
            "tok\tNewline\t\nstmt\tlet\tlet\t1\tx\n"
            "tok\tNewline\t\nsym\ty\tvar\t1\ntok\tNewline\t\n"
            "tok\tCloseBrace\t}\n");
  // stmt/Newline records pass the checker untouched — balanced braces,
  // no reserved names, so the product is byte-identical to resolve's.
  EXPECT_EQ(readStr(passAgents[4], "check_product_text"),
            "sym\tA\tagent\t0\ntok\tNewline\t\ntok\tOpenBrace\t{\n"
            "tok\tNewline\t\nstmt\tlet\tlet\t1\tx\n"
            "tok\tNewline\t\nsym\ty\tvar\t1\ntok\tNewline\t\n"
            "tok\tCloseBrace\t}\n");
  // No operator toks in this source — the emit stage passes through.
  EXPECT_EQ(readStr(passAgents[5], "emit_product_text"),
            "sym\tA\tagent\t0\ntok\tNewline\t\ntok\tOpenBrace\t{\n"
            "tok\tNewline\t\nstmt\tlet\tlet\t1\tx\n"
            "tok\tNewline\t\nsym\ty\tvar\t1\ntok\tNewline\t\n"
            "tok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[6], "lower_product_text"),
            "decl\tdecl.agent\tA\t0\ntok\tNewline\t\ntok\tOpenBrace\t{\n"
            "tok\tNewline\t\nstmt\tlet\tlet\t1\tx\n"
            "tok\tNewline\t\ndecl\tdecl.field\ty\t1\ntok\tNewline\t\n"
            "tok\tCloseBrace\t}\n");
  // frag 1's parent survived the newline between `agent A` and `{` —
  // the Newline arm keeps pending alive until the OpenBrace consumes it.
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "frag\t0\tdecl.agent\tA\t-\ntok\tNewline\t\ntok\tOpenBrace\t{\n"
            "tok\tNewline\t\nstmt\tlet\tlet\t1\tx\t0\n"
            "tok\tNewline\t\nfrag\t1\tdecl.field\ty\t0\ntok\tNewline\t\n"
            "tok\tCloseBrace\t}\nimage\t2\n");
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // A sixth compile nests declarations two deep — `agent B` inside
  // `agent A`, `var x` inside `agent B` — so the assembler's ordinal
  // stack must hold two entries and frag 2's parent is frag 1, not
  // frag 0. Single-line and ten tokens, so every stage stays inside
  // the per-turn member-call budget.
  xanadu::vagent::TermBuilder term6Builder{h.ctx.core, "CompileRequested"};
  term6Builder.field("text", arena.makeCell("agent A{agent B{var x}}"));
  const auto term6 = term6Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term6});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "sixth-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "sixth-walk host turn " << i;
  }
  EXPECT_EQ(readStr(passAgents[1], "parse_product_text"),
            "decl\tagent\tA\t0\ntok\tOpenBrace\t{\ndecl\tagent\tB\t1\n"
            "tok\tOpenBrace\t{\ndecl\tvar\tx\t2\ntok\tCloseBrace\t}\n"
            "tok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[2], "resolve_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\nsym\tB\tagent\t1\n"
            "tok\tOpenBrace\t{\nsym\tx\tvar\t2\ntok\tCloseBrace\t}\n"
            "tok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[4], "check_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\nsym\tB\tagent\t1\n"
            "tok\tOpenBrace\t{\nsym\tx\tvar\t2\ntok\tCloseBrace\t}\n"
            "tok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[5], "emit_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\nsym\tB\tagent\t1\n"
            "tok\tOpenBrace\t{\nsym\tx\tvar\t2\ntok\tCloseBrace\t}\n"
            "tok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[6], "lower_product_text"),
            "decl\tdecl.agent\tA\t0\ntok\tOpenBrace\t{\n"
            "decl\tdecl.agent\tB\t1\ntok\tOpenBrace\t{\n"
            "decl\tdecl.field\tx\t2\ntok\tCloseBrace\t}\n"
            "tok\tCloseBrace\t}\n");
  // frag 2 parents to frag 1 (the inner agent), proving the stack
  // holds both open decl ordinals — "1,0" top-first — until each
  // '1'-flagged CloseBrace pops its own.
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "frag\t0\tdecl.agent\tA\t-\ntok\tOpenBrace\t{\n"
            "frag\t1\tdecl.agent\tB\t0\ntok\tOpenBrace\t{\n"
            "frag\t2\tdecl.field\tx\t1\ntok\tCloseBrace\t}\n"
            "tok\tCloseBrace\t}\nimage\t3\n");
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // A seventh compile exercises import paths: `import std:meta`
  // lexes as Identifier/Colon/Identifier, and decl_tail's single-token
  // name read would truncate it to "std" — import_scan instead joins
  // the token texts through the Newline into "std:meta". The import
  // stays a `sym` record downstream (program structure, not a decl
  // the lowerer adjudicates) while `agent A` still becomes frag 0.
  xanadu::vagent::TermBuilder term7Builder{h.ctx.core, "CompileRequested"};
  term7Builder.field("text", arena.makeCell("import std:meta\nagent A{}"));
  const auto term7 = term7Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term7});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "seventh-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "seventh-walk host turn " << i;
  }
  EXPECT_EQ(readStr(passAgents[1], "parse_product_text"),
            "decl\timport\tstd : meta\t0\ntok\tNewline\t\n"
            "decl\tagent\tA\t0\ntok\tOpenBrace\t{\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[2], "resolve_product_text"),
            "sym\tstd : meta\timport\t0\ntok\tNewline\t\n"
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[4], "check_product_text"),
            "sym\tstd : meta\timport\t0\ntok\tNewline\t\n"
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[5], "emit_product_text"),
            "sym\tstd : meta\timport\t0\ntok\tNewline\t\n"
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\ntok\tCloseBrace\t}\n");
  // import maps to no canonical kind, so its sym passes the lowerer
  // untouched; only `agent A` becomes a decl record and frag.
  EXPECT_EQ(readStr(passAgents[6], "lower_product_text"),
            "sym\tstd : meta\timport\t0\ntok\tNewline\t\n"
            "decl\tdecl.agent\tA\t0\ntok\tOpenBrace\t{\n"
            "tok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "sym\tstd : meta\timport\t0\ntok\tNewline\t\n"
            "frag\t0\tdecl.agent\tA\t-\ntok\tOpenBrace\t{\n"
            "tok\tCloseBrace\t}\nimage\t1\n");
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // An eighth compile exercises the widened keyword sets: `predicate`
  // is a decl keyword the old table missed (canonical decl.predicate),
  // its `(x:Int)` parameter list is signature material, `stop` is an
  // action verb the stmt classifier now knows, and — the subtle part —
  // sig_scan must terminate the signature *before* the `stop` head or
  // it would swallow the statement into the sig text. Nine tokens,
  // single line, inside the lexer budget.
  xanadu::vagent::TermBuilder term8Builder{h.ctx.core, "CompileRequested"};
  term8Builder.field("text", arena.makeCell("predicate p(x:Int) stop y"));
  const auto term8 = term8Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term8});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "eighth-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "eighth-walk host turn " << i;
  }
  // The sig record stops at the `stop` Keyword — head keywords
  // terminate signatures and reprocess as their own records, so `stop`
  // still becomes a stmt head and `y` its extent token.
  EXPECT_EQ(readStr(passAgents[1], "parse_product_text"),
            "decl\tpredicate\tp\t0\nsig\tpredicate\tp\t0\t( x : Int )\n"
            "stmt\tstop\tstop\t0\t-\ntok\tIdentifier\ty\n");
  EXPECT_EQ(readStr(passAgents[2], "resolve_product_text"),
            "sym\tp\tpredicate\t0\nsig\tpredicate\tp\t0\t( x : Int )\n"
            "stmt\tstop\tstop\t0\t-\ntok\tIdentifier\ty\n");
  EXPECT_EQ(readStr(passAgents[4], "check_product_text"),
            "sym\tp\tpredicate\t0\nsig\tpredicate\tp\t0\t( x : Int )\n"
            "stmt\tstop\tstop\t0\t-\ntok\tIdentifier\ty\n");
  EXPECT_EQ(readStr(passAgents[6], "lower_product_text"),
            "decl\tdecl.predicate\tp\t0\nsig\tpredicate\tp\t0\t( x : Int )\n"
            "stmt\tstop\tstop\t0\t-\ntok\tIdentifier\ty\n");
  // frag 0 is the predicate itself (top-level, no parent); its sig's
  // owner is frag 0 — pending at sig time. `stop` has no enclosing
  // fragment ("-") and its body lookahead captures `y`.
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "frag\t0\tdecl.predicate\tp\t-\n"
            "sig\tpredicate\tp\t0\t( x : Int )\t0\n"
            "stmt\tstop\tstop\t0\t-\t-\ty\ntok\tIdentifier\ty\n"
            "image\t1\n");
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // A ninth compile exercises `uses` — a member decl whose name is a
  // comma list, not one identifier. decl_tail routes it through
  // import_scan like `import`, joining `Foo,Bar` into the decl name;
  // the scan's new brace terminator keeps `uses Foo }` from swallowing
  // the enclosing CloseBrace. decl.uses lowers and numbers frag 1
  // under agent A.
  xanadu::vagent::TermBuilder term9Builder{h.ctx.core, "CompileRequested"};
  term9Builder.field("text", arena.makeCell("agent A{uses Foo,Bar}"));
  const auto term9 = term9Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term9});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "ninth-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "ninth-walk host turn " << i;
  }
  EXPECT_EQ(readStr(passAgents[1], "parse_product_text"),
            "decl\tagent\tA\t0\ntok\tOpenBrace\t{\n"
            "decl\tuses\tFoo,Bar\t1\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[2], "resolve_product_text"),
            "sym\tA\tagent\t0\ntok\tOpenBrace\t{\n"
            "sym\tFoo,Bar\tuses\t1\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[6], "lower_product_text"),
            "decl\tdecl.agent\tA\t0\ntok\tOpenBrace\t{\n"
            "decl\tdecl.uses\tFoo,Bar\t1\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "frag\t0\tdecl.agent\tA\t-\ntok\tOpenBrace\t{\n"
            "frag\t1\tdecl.uses\tFoo,Bar\t0\ntok\tCloseBrace\t}\n"
            "image\t2\n");
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // A tenth compile exercises the behavior/behavioruse context split:
  // top-level `behavior T{}` is DeclKind::Behavior, but `behavior U`
  // inside agent A's body is the behavior-use member — the lowerer
  // remaps on depth != "0" since decl.behavioruse was previously
  // unreachable. Eleven tokens across two lines.
  xanadu::vagent::TermBuilder term10Builder{h.ctx.core, "CompileRequested"};
  term10Builder.field("text", arena.makeCell("behavior T{}\nagent A{behavior U}"));
  const auto term10 = term10Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term10});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "tenth-walk pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx))
        << "tenth-walk host turn " << i;
  }
  EXPECT_EQ(readStr(passAgents[1], "parse_product_text"),
            "decl\tbehavior\tT\t0\ntok\tOpenBrace\t{\ntok\tCloseBrace\t}\n"
            "tok\tNewline\t\ndecl\tagent\tA\t0\ntok\tOpenBrace\t{\n"
            "decl\tbehavior\tU\t1\ntok\tCloseBrace\t}\n");
  EXPECT_EQ(readStr(passAgents[2], "resolve_product_text"),
            "sym\tT\tbehavior\t0\ntok\tOpenBrace\t{\ntok\tCloseBrace\t}\n"
            "tok\tNewline\t\nsym\tA\tagent\t0\ntok\tOpenBrace\t{\n"
            "sym\tU\tbehavior\t1\ntok\tCloseBrace\t}\n");
  // T stays decl.behavior at depth 0; U becomes decl.behavioruse at
  // depth 1 — the member-position remap.
  EXPECT_EQ(readStr(passAgents[6], "lower_product_text"),
            "decl\tdecl.behavior\tT\t0\ntok\tOpenBrace\t{\n"
            "tok\tCloseBrace\t}\ntok\tNewline\t\n"
            "decl\tdecl.agent\tA\t0\ntok\tOpenBrace\t{\n"
            "decl\tdecl.behavioruse\tU\t1\ntok\tCloseBrace\t}\n");
  // frag 2 parents to frag 1 (agent A); T's empty `{}` body pushed and
  // popped frag 0 without disturbing the stack.
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "frag\t0\tdecl.behavior\tT\t-\ntok\tOpenBrace\t{\n"
            "tok\tCloseBrace\t}\ntok\tNewline\t\n"
            "frag\t1\tdecl.agent\tA\t-\ntok\tOpenBrace\t{\n"
            "frag\t2\tdecl.behavioruse\tU\t1\ntok\tCloseBrace\t}\n"
            "image\t3\n");
  // The C++ manifest reader agrees with the .vagent assembler on the
  // real product: three frags, the behavioruse member parented to
  // agent A, and extent lines owned by their enclosing frag — T's
  // empty `{}` pushed and popped frag 0 without leaking into A's.
  const auto manifest10 =
      parseStagedManifest(readStr(passAgents[7], "assemble_product_text"));
  ASSERT_TRUE(manifest10) << manifest10.error();
  EXPECT_TRUE(manifest10->hasImageTrailer);
  EXPECT_EQ(manifest10->fragCount, 3u);
  ASSERT_EQ(manifest10->frags.size(), 3u);
  EXPECT_EQ(manifest10->frags[0].canonical, "decl.behavior");
  EXPECT_EQ(manifest10->frags[0].parent, std::nullopt);
  EXPECT_EQ(manifest10->frags[1].canonical, "decl.agent");
  EXPECT_EQ(manifest10->frags[1].parent, std::nullopt);
  EXPECT_EQ(manifest10->frags[2].canonical, "decl.behavioruse");
  EXPECT_EQ(manifest10->frags[2].parent, 1u);
  ASSERT_EQ(manifest10->lines.size(), 9u);
  EXPECT_EQ(manifest10->lines[6].owner, 1u); // frag 2 decl line
  EXPECT_EQ(manifest10->lines[7].owner, 1u); // closes agent A's body
  EXPECT_EQ(manifest10->lines[8].kind, ManifestKind::Other);
  EXPECT_EQ(manifest10->lines[8].owner, std::nullopt);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedCompilerMaterializesLiveDef) {
  ExecutorHarness h;
  VagentExecutor exec;
  auto &arena = h.ctx.arena;

  const auto readStdlib = [](std::string_view name) {
    std::ifstream input(std::string{"apps/common/xanadu/vagent/stdlib/"} +
                        std::string{name});
    EXPECT_TRUE(input.is_open()) << name;
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  auto image = h.lower(readStdlib("compiler.vagent") +
                       "agent Host { behavior StagedCompiler }\n");
  ASSERT_TRUE(image);
  const CellRef host                                         = image->agents[0];
  const std::vector<std::pair<int, std::string>> passModules = {
      {2, "lexer.vagent"},  {3, "parser.vagent"},  {4, "resolve.vagent"},
      {5, "expand.vagent"}, {6, "checker.vagent"}, {7, "emitter.vagent"},
      {8, "decls.vagent"},  {9, "fragment.vagent"}};
  std::vector<CellRef> passAgents;
  for (const auto &[seq, file] : passModules) {
    auto pass = h.lower(readStdlib(file));
    ASSERT_TRUE(pass) << file;
    ASSERT_EQ(pass->agents.size(), 1u) << file;
    passAgents.push_back(pass->agents[0]);
  }

  const auto routeDeliver = [&](CellRef from) {
    const auto outbox =
        VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, from);
    for (const auto &e : outbox) {
      const auto deliveries =
          VagentExecutor::route(h.ctx.arena, h.ctx.core, h.ctx.core.home(), e);
      for (const auto &d : deliveries) exec.deliver(h.ctx.arena, h.ctx.core, d);
    }
  };

  const auto readStr = [&](CellRef agent, std::string_view name) {
    const auto rec = varsRecord(h.ctx.arena, h.ctx.core, agent, name, false);
    if (!rec) return std::string{"<no-record>"};
    const auto val =
        h.ctx.arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
    return val ? std::string{h.ctx.arena.textOf(*val)} : std::string{"<none>"};
  };

  // `def f(){1}` through all eight stages, then the assembled manifest
  // feeds materializeFragment directly — the live-pipeline counterpart
  // of StagedMaterializeBuildsFragment's literal fixture.
  xanadu::vagent::TermBuilder termBuilder{h.ctx.core, "CompileRequested"};
  termBuilder.field("text", arena.makeCell("def f(){1}"));
  const auto term = termBuilder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    ASSERT_TRUE(exec(h.execution("", passModules[i].first), h.ctx))
        << "pass turn " << i;
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx)) << "host turn " << i;
  }
  // `def` canonicalizes to decl.fn; `()` is an empty Params signature;
  // the body's lone Integer is the result expression's extent.
  EXPECT_EQ(readStr(passAgents[7], "assemble_product_text"),
            "frag\t0\tdecl.fn\tf\t-\nsig\tdef\tf\t0\t( )\t0\n"
            "tok\tOpenBrace\t{\ntok\tInteger\t1\ntok\tCloseBrace\t}\n"
            "image\t1\n");
  const auto manifest =
      parseStagedManifest(readStr(passAgents[7], "assemble_product_text"));
  ASSERT_TRUE(manifest) << manifest.error();
  ASSERT_EQ(manifest->frags.size(), 1u);
  EXPECT_EQ(manifest->frags[0].canonical, "decl.fn");
  // Materialize into a fresh arena: the manifest is arena-independent
  // text, and registerCode's closed-world checks scale with program
  // size — the pipeline arena already holds nine lowered module images.
  ExecutorHarness target;
  auto &targetArena     = target.ctx.arena;
  const auto targetHost = target.lower("agent Host {}");
  ASSERT_TRUE(targetHost);
  auto binds = mintMetaBindSet(targetArena, target.ctx.core,
                               target.ctx.core.home(), targetHost->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(target.ctx.core, target.ctx.vm, *binds);
  const auto emitted = materializeFragment(targetArena, target.ctx.core,
                                           target.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(emitted.ok) << emitted.error;
  ASSERT_TRUE(emitted.head.has_value());
  EXPECT_EQ(targetArena.outstandingMarks(), 0u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // Second walk: a let-bound local feeding the result — proves the
  // stmt record, its `:=` extent strip, and env resolution all agree
  // with what the .vagent stages actually emit, not just the fixture.
  // Kept at twelve tokens: the lexer spends ~4 member calls per token
  // against the ~55-per-turn budget (see the mega-walk's fifth source).
  xanadu::vagent::TermBuilder term2Builder{h.ctx.core, "CompileRequested"};
  term2Builder.field("text", arena.makeCell("def g(){let x:=1\nx}"));
  const auto term2 = term2Builder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = host,
                        .percept     = "CompileRequested",
                        .payloadCell = term2});
  ASSERT_TRUE(exec(h.execution("", 1), h.ctx));
  for (std::size_t i = 0; i < passAgents.size(); ++i) {
    routeDeliver(host);
    auto passResult = exec(h.execution("", passModules[i].first), h.ctx);
    if (!passResult) {
      const auto err  = static_cast<int>(passResult.error());
      const auto turn = h.turnOf(passAgents[i]).value_or(std::int64_t{-1});
      ADD_FAILURE() << "pass turn " << i << " seq " << passModules[i].first
                    << " err=" << err << " turn=" << turn;
      return;
    }
    routeDeliver(passAgents[i]);
    ASSERT_TRUE(exec(h.execution("", 1), h.ctx)) << "host turn " << i;
  }
  const auto product2 = readStr(passAgents[7], "assemble_product_text");
  EXPECT_NE(product2.find("stmt\tlet\tlet"), std::string::npos) << product2;
  const auto manifest2 = parseStagedManifest(product2);
  ASSERT_TRUE(manifest2) << manifest2.error();
  ASSERT_EQ(manifest2->frags.size(), 1u);
  const auto emitted2 = materializeFragment(targetArena, target.ctx.core,
                                            target.ctx.vm, meta, *manifest2, 0);
  ASSERT_TRUE(emitted2.ok) << emitted2.error;
  ASSERT_TRUE(emitted2.head.has_value());
  EXPECT_EQ(targetArena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedCompilerRefusesEmptySource) {
  ExecutorHarness h;
  VagentExecutor exec;
  auto &arena = h.ctx.arena;

  std::ifstream input("apps/common/xanadu/vagent/stdlib/compiler.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  const auto image =
      h.lower(buffer.str() + "agent Host { behavior StagedCompiler }\n");
  ASSERT_TRUE(image);

  xanadu::vagent::TermBuilder termBuilder{h.ctx.core, "CompileRequested"};
  termBuilder.field("text", arena.makeCell(""));
  const auto term = termBuilder.build();
  exec.deliver(arena, h.ctx.core,
               Delivery{.agent       = image->agentCell,
                        .percept     = "CompileRequested",
                        .payloadCell = term});
  ASSERT_TRUE(exec(h.execution(), h.ctx));

  const auto outbox =
      VagentExecutor::drainOutbox(arena, h.ctx.core, image->agentCell);
  // One CompileRefused at the lex stage — no StageRequests at all.
  EXPECT_EQ(outbox.size(), 1u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedManifestParsesAssembledImage) {
  // The C++ half of the assemble contract: frag/sig/stmt records parse
  // typed, and every line carries the frag ordinal whose body brace
  // encloses it — replaying fragment.vagent's pending + brace-flag
  // stack. The literal below mirrors real assembler output: agent A
  // holds a var field (sig, no body) and a def whose let statement owns
  // an expression extent.
  const std::string image = "frag\t0\tdecl.agent\tA\t-\n"
                            "tok\tOpenBrace\t{\n"
                            "frag\t1\tdecl.field\tx\t0\n"
                            "sig\tvar\tx\t1\t: Int\t1\n"
                            "frag\t2\tdecl.fn\tf\t0\n"
                            "sig\tdef\tf\t1\t( a : Int ) : Int\t2\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\ty\t2\t:= a + 1\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\ta\n"
                            "op\t0\t#ADD\t+\n"
                            "tok\tInteger\t1\n"
                            "tok\tNewline\t\n"
                            "tok\tCloseBrace\t}\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t3\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  EXPECT_TRUE(manifest->hasImageTrailer);
  EXPECT_EQ(manifest->fragCount, 3u);
  ASSERT_EQ(manifest->frags.size(), 3u);
  EXPECT_EQ(manifest->frags[0].canonical, "decl.agent");
  EXPECT_EQ(manifest->frags[0].parent, std::nullopt);
  EXPECT_EQ(manifest->frags[1].parent, 0u);
  EXPECT_EQ(manifest->frags[2].parent, 0u);
  ASSERT_EQ(manifest->sigs.size(), 2u);
  EXPECT_EQ(manifest->sigs[0].text, ": Int");
  EXPECT_EQ(manifest->sigs[0].owner, 1u);
  EXPECT_EQ(manifest->sigs[1].text, "( a : Int ) : Int");
  EXPECT_EQ(manifest->sigs[1].owner, 2u);
  ASSERT_EQ(manifest->stmts.size(), 1u);
  EXPECT_EQ(manifest->stmts[0].name, "y");
  EXPECT_EQ(manifest->stmts[0].parent, 2u);
  EXPECT_EQ(manifest->stmts[0].body, ":= a + 1");
  // Ownership: extent records sit inside frag 2's braces; the stmt
  // head's parent is frag 2 as well. The `{` that opens frag 2's body
  // is itself inside frag 0's braces — owner names the frag enclosing
  // the line's position, not the frag the brace belongs to.
  ASSERT_EQ(manifest->lines.size(), 16u);
  EXPECT_EQ(manifest->lines[0].kind, ManifestKind::Frag);
  EXPECT_EQ(manifest->lines[0].owner, std::nullopt);
  EXPECT_EQ(manifest->lines[1].kind, ManifestKind::Tok);
  EXPECT_EQ(manifest->lines[1].owner, std::nullopt);
  EXPECT_EQ(manifest->lines[2].owner, 0u); // frag 1 decl line
  EXPECT_EQ(manifest->lines[3].kind, ManifestKind::Sig);
  EXPECT_EQ(manifest->lines[3].owner, 0u);
  EXPECT_EQ(manifest->lines[4].owner, 0u); // frag 2 decl line
  EXPECT_EQ(manifest->lines[5].kind, ManifestKind::Sig);
  EXPECT_EQ(manifest->lines[5].owner, 0u);
  EXPECT_EQ(manifest->lines[6].kind, ManifestKind::Tok);
  EXPECT_EQ(manifest->lines[6].owner, 0u); // frag 2's `{`, inside frag 0
  EXPECT_EQ(manifest->lines[7].kind, ManifestKind::Stmt);
  EXPECT_EQ(manifest->lines[7].owner, 2u);
  EXPECT_EQ(manifest->lines[8].kind, ManifestKind::Tok);
  EXPECT_EQ(manifest->lines[8].owner, 2u);
  EXPECT_EQ(manifest->lines[9].kind, ManifestKind::Tok);
  EXPECT_EQ(manifest->lines[9].owner, 2u);
  EXPECT_EQ(manifest->lines[10].kind, ManifestKind::Op);
  EXPECT_EQ(manifest->lines[10].owner, 2u);
  EXPECT_EQ(manifest->lines[12].kind, ManifestKind::Tok);
  EXPECT_EQ(manifest->lines[12].owner, 2u); // Newline keeps frag 2 open
  EXPECT_EQ(manifest->lines[13].owner, 2u); // closes frag 2's body
  EXPECT_EQ(manifest->lines[14].owner, 0u); // closes frag 0's body
  EXPECT_EQ(manifest->lines[14].raw, "tok\tCloseBrace\t}");
  EXPECT_EQ(manifest->lines[15].kind, ManifestKind::Other);
  EXPECT_EQ(manifest->lines[15].owner, std::nullopt);
}

TEST(VagentExecutorTest, StagedManifestRecordLiteralKeepsStack) {
  // A record literal's braces are expression braces, not decl bodies —
  // fragment.vagent marks them '0' in bflags so their `}` can't pop the
  // decl stack. The reader replays the same rule: `Seen{v:1}` inside a
  // statement extent must not steal frag 0's parentage from the lines
  // that follow.
  const std::string image = "frag\t0\tdecl.agent\tA\t-\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\ts\t0\t:= Seen { v : 1 }\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tSeen\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tv\n"
                            "tok\tColon\t:\n"
                            "tok\tInteger\t1\n"
                            "tok\tCloseBrace\t}\n"
                            "tok\tNewline\t\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  ASSERT_EQ(manifest->stmts.size(), 1u);
  EXPECT_EQ(manifest->stmts[0].body, ":= Seen { v : 1 }");
  // Every extent line — including the record literal's own braces —
  // stays owned by frag 0; only frag 0's real close pops it.
  for (std::size_t i = 2; i + 1 < manifest->lines.size(); ++i)
    EXPECT_EQ(manifest->lines[i].owner, 0u) << "line " << i;
  EXPECT_EQ(manifest->lines.back().kind, ManifestKind::Other);
  EXPECT_EQ(manifest->lines.back().owner, std::nullopt);
}

TEST(VagentExecutorTest, StagedManifestExtractsRecordFields) {
  // record/event bodies carry `name: Type` pairs as flat toks — the
  // reader's owner tags make them recoverable: Identifier+Colon starts
  // a field, type tokens run to Comma/Newline/close. A nested `var`
  // member inside the record is a frag+sig pair, not a field.
  const std::string image = "frag\t0\tdecl.event\tE\t-\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tstage\n"
                            "tok\tColon\t:\n"
                            "tok\tIdentifier\tStr\n"
                            "tok\tComma\t,\n"
                            "tok\tIdentifier\tproduct\n"
                            "tok\tColon\t:\n"
                            "tok\tIdentifier\tOpt\n"
                            "tok\tLess\t<\n"
                            "tok\tIdentifier\tCell\n"
                            "tok\tGreater\t>\n"
                            "tok\tNewline\t\n"
                            "tok\tIdentifier\tcount\n"
                            "tok\tColon\t:\n"
                            "tok\tIdentifier\tInt\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t1\tdecl.record\tR\t-\n"
                            "tok\tOpenBrace\t{\n"
                            "frag\t2\tdecl.field\tinner\t1\n"
                            "sig\tvar\tinner\t2\t: Int\t2\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t3\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto fields = recordFields(*manifest);
  ASSERT_EQ(fields.size(), 3u);
  EXPECT_EQ(fields[0].name, "stage");
  EXPECT_EQ(fields[0].type, "Str");
  EXPECT_EQ(fields[0].owner, 0u);
  EXPECT_EQ(fields[1].name, "product");
  EXPECT_EQ(fields[1].type, "Opt < Cell >");
  EXPECT_EQ(fields[1].owner, 0u);
  EXPECT_EQ(fields[2].name, "count");
  EXPECT_EQ(fields[2].type, "Int");
  EXPECT_EQ(fields[2].owner, 0u);
}

TEST(VagentExecutorTest, StagedExpressionParsesPrecedence) {
  // parseExpression climbs the §8.4 table over the extent vocabulary:
  // op records arrive as #NAMEs, word operators as Keyword toks, and
  // the doubled-char pairs (??, .., &&, ||) rebuild from single toks.
  using ET       = xanadu::vagent::ExprToken;
  const auto tok = [](std::string_view k, std::string_view x) {
    return ET{.kind = k, .text = x};
  };

  { // `let x := 1 + 2 * 3` — the binding marker strips, * binds tighter.
    const std::vector<ET> t = {tok("Assign", ":="), tok("Integer", "1"),
                               tok("#ADD", "+"),    tok("Integer", "2"),
                               tok("#MUL", "*"),    tok("Integer", "3")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Binary);
    EXPECT_EQ(p.root.op, "#ADD");
    ASSERT_EQ(p.root.args.size(), 2u);
    EXPECT_EQ(p.root.args[0].kind, ManifestExprKind::Literal);
    EXPECT_EQ(p.root.args[0].text, "1");
    ASSERT_EQ(p.root.args[1].kind, ManifestExprKind::Binary);
    EXPECT_EQ(p.root.args[1].op, "#MUL");
  }
  { // `a - b` — #SUB is the emitter's disambiguated binary minus.
    const std::vector<ET> t = {tok("Identifier", "a"), tok("#SUB", "-"),
                               tok("Identifier", "b")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Binary);
    EXPECT_EQ(p.root.op, "#SUB");
  }
  { // `-x` — prefix #NEG.
    const std::vector<ET> t = {tok("#NEG", "-"), tok("Identifier", "x")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Unary);
    EXPECT_EQ(p.root.op, "#NEG");
    ASSERT_EQ(p.root.args.size(), 1u);
    EXPECT_EQ(p.root.args[0].kind, ManifestExprKind::Ident);
  }
  { // `not x == 2` — not's operand minimum is 8: not (x == 2).
    const std::vector<ET> t = {tok("Keyword", "not"), tok("Identifier", "x"),
                               tok("#EQ", "=="), tok("Integer", "2")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Unary);
    EXPECT_EQ(p.root.op, "not");
    ASSERT_EQ(p.root.args.size(), 1u);
    EXPECT_EQ(p.root.args[0].kind, ManifestExprKind::Binary);
    EXPECT_EQ(p.root.args[0].op, "#EQ");
  }
  { // `f(x).y[0]` — call, member access, index postfix chain.
    const std::vector<ET> t = {tok("Identifier", "f"),  tok("OpenParen", "("),
                               tok("Identifier", "x"),  tok("CloseParen", ")"),
                               tok("Dot", "."),         tok("Identifier", "y"),
                               tok("OpenBracket", "["), tok("Integer", "0"),
                               tok("CloseBracket", "]")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Index);
    ASSERT_EQ(p.root.args.size(), 2u);
    EXPECT_EQ(p.root.args[1].kind, ManifestExprKind::Literal);
    ASSERT_EQ(p.root.args[0].kind, ManifestExprKind::Access);
    EXPECT_EQ(p.root.args[0].text, "y");
    ASSERT_EQ(p.root.args[0].args[0].kind, ManifestExprKind::Call);
    EXPECT_EQ(p.root.args[0].args[0].args[0].kind, ManifestExprKind::Ident);
    EXPECT_EQ(p.root.args[0].args[0].args[0].text, "f");
  }
  { // `Seen{v:1}` — record construction keeps the type name + fields.
    const std::vector<ET> t = {
        tok("Identifier", "Seen"), tok("OpenBrace", "{"),
        tok("Identifier", "v"),    tok("Colon", ":"),
        tok("Integer", "1"),       tok("CloseBrace", "}")};
    const auto p = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Record);
    EXPECT_EQ(p.root.text, "Seen");
    ASSERT_EQ(p.root.fields.size(), 1u);
    EXPECT_EQ(p.root.fields[0].name, "v");
    ASSERT_LT(p.root.fields[0].value, p.values.size());
    EXPECT_EQ(p.values[p.root.fields[0].value].kind, ManifestExprKind::Literal);
  }
  { // `a to b by c` — the range production's optional step.
    const std::vector<ET> t = {tok("Identifier", "a"), tok("Keyword", "to"),
                               tok("Identifier", "b"), tok("Keyword", "by"),
                               tok("Identifier", "c")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Binary);
    EXPECT_EQ(p.root.op, "to");
    ASSERT_EQ(p.root.args.size(), 3u);
    EXPECT_EQ(p.root.args[2].kind, ManifestExprKind::Ident);
    EXPECT_EQ(p.root.args[2].text, "c");
  }
  { // `a == b == c` — nonassoc violation degrades to Other, raw kept.
    const std::vector<ET> t = {tok("Identifier", "a"), tok("#EQ", "=="),
                               tok("Identifier", "b"), tok("#EQ", "=="),
                               tok("Identifier", "c")};
    const auto p            = parseExpression(t);
    EXPECT_EQ(p.root.kind, ManifestExprKind::Other);
    EXPECT_EQ(p.root.text, "a == b == c");
  }
  { // `x := if c then a else b` — args carry [cond, then, else].
    const std::vector<ET> t = {tok("Assign", ":="),    tok("Keyword", "if"),
                               tok("Identifier", "c"), tok("Keyword", "then"),
                               tok("Identifier", "a"), tok("Keyword", "else"),
                               tok("Identifier", "b")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::If);
    ASSERT_EQ(p.root.args.size(), 3u);
    EXPECT_EQ(p.root.args[0].kind, ManifestExprKind::Ident);
    EXPECT_EQ(p.root.args[0].text, "c");
    EXPECT_EQ(p.root.args[1].kind, ManifestExprKind::Ident);
    EXPECT_EQ(p.root.args[1].text, "a");
    EXPECT_EQ(p.root.args[2].kind, ManifestExprKind::Ident);
    EXPECT_EQ(p.root.args[2].text, "b");
  }
  { // `if c then a` — no else stays two args; emitIf defaults it.
    const std::vector<ET> t = {tok("Keyword", "if"), tok("Identifier", "c"),
                               tok("Keyword", "then"), tok("Identifier", "a")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::If);
    ASSERT_EQ(p.root.args.size(), 2u);
    EXPECT_EQ(p.root.args[1].text, "a");
  }
  { // `2 cells"d.step"` — path navigation is postfix on the operand.
    const std::vector<ET> t = {tok("Integer", "2"), tok("CellsPath", "d.step")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Access);
    EXPECT_EQ(p.root.text, "d.step");
    ASSERT_EQ(p.root.args.size(), 1u);
    EXPECT_EQ(p.root.args[0].kind, ManifestExprKind::Literal);
    EXPECT_EQ(p.root.args[0].text, "2");
  }
  { // `a?.b` — Scan+Dot+name postfix is SafeNav, not scan-then-access.
    const std::vector<ET> t = {tok("Identifier", "a"), tok("Scan", "?"),
                               tok("Dot", "."), tok("Identifier", "b")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::SafeNav);
    EXPECT_EQ(p.root.text, "b");
    ASSERT_EQ(p.root.args.size(), 1u);
    EXPECT_EQ(p.root.args[0].kind, ManifestExprKind::Ident);
    EXPECT_EQ(p.root.args[0].text, "a");
  }
  { // `a ?? b` — the doubled Scan pair rebuilds as one op.
    const std::vector<ET> t = {tok("Identifier", "a"), tok("Scan", "?"),
                               tok("Scan", "?"), tok("Identifier", "b")};
    const auto p            = parseExpression(t);
    ASSERT_EQ(p.root.kind, ManifestExprKind::Binary);
    EXPECT_EQ(p.root.op, "??");
  }
}

TEST(VagentExecutorTest, StagedStmtExtentFeedsExpression) {
  // stmtExtent + exprTokens + parseExpression chain: a `let` inside an
  // agent body yields its extent lines, and the extent parses to the
  // same tree the token-level test proves.
  const std::string image = "frag\t0\tdecl.agent\tA\t-\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\tx\t0\t:= 1 + 2\n"
                            "tok\tAssign\t:=\n"
                            "tok\tInteger\t1\n"
                            "op\t0\t#ADD\t+\n"
                            "tok\tInteger\t2\n"
                            "tok\tNewline\t\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  ASSERT_EQ(manifest->stmts.size(), 1u);
  const auto &stmt = manifest->stmts[0];
  EXPECT_EQ(stmt.name, "x");
  ASSERT_TRUE(stmt.parent.has_value());
  EXPECT_EQ(*stmt.parent, 0u);
  const auto [lo, hi] = stmtExtent(*manifest, stmt);
  EXPECT_EQ(hi - lo, 4u);
  const auto toks = exprTokens(*manifest, lo, hi);
  ASSERT_EQ(toks.size(), 4u);
  EXPECT_EQ(toks[0].kind, "Assign");
  EXPECT_EQ(toks[2].kind, "#ADD");
  const auto p = parseExpression(toks);
  ASSERT_EQ(p.root.kind, ManifestExprKind::Binary);
  EXPECT_EQ(p.root.op, "#ADD");
  EXPECT_EQ(p.root.args[0].text, "1");
  EXPECT_EQ(p.root.args[1].text, "2");
}

TEST(VagentExecutorTest, StagedMaterializeBuildsFragment) {
  // materializeFragment closes the chain: manifest frag + sig + body
  // extent → opcode DAG → spec cell → buildFragmentFromSpec →
  // validate → registerCode. `def f(x: Int): Int { return x + 1 }`
  // lowers to Resolve(x) → Add(x, 1) → Value/Return behind a spec
  // carrying entry/result/produced slots, the Int result type, and
  // the x:Int parameter on +d.grab.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( x : Int ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tIdentifier\tx\n"
                            "op\t0\t#ADD\t+\n"
                            "tok\tInteger\t1\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeEmptyParamsLiteralBody) {
  // The live-pipeline shape `def f(){1}` produces: empty `()` params,
  // no `return` keyword, a bare Integer body. Distinct from the
  // x + 1 fixture — no Resolve ops, no tracked literal cell.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( )\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tInteger\t1\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRecordLiteral) {
  // `Seen{v: x}` marshals statically through marshalTermExpr — the
  // param identifier resolves to its Resolve slot, the field name
  // lands on +d.name, and the result is a cell ref, not an opcode
  // output.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tr\t-\n"
                            "sig\tdef\tr\t0\t( x : Int ) : Cell\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tIdentifier\tSeen\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tv\n"
                            "tok\tColon\t:\n"
                            "tok\tIdentifier\tx\n"
                            "tok\tCloseBrace\t}\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRefusesRecordCallField) {
  // A call inside a record literal is outside the ground-term marshal
  // boundary — named refusal, not silent wrong bytecode.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tr\t-\n"
                            "sig\tdef\tr\t0\t( ) : Cell\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tIdentifier\tSeen\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tv\n"
                            "tok\tColon\t:\n"
                            "tok\tIdentifier\th\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tInteger\t1\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  EXPECT_FALSE(result.ok);
}

TEST(VagentExecutorTest, StagedMaterializeContainerExprs) {
  // List/range/coalesce/none all lower through the host-call and
  // canonical-cell forms compiler.cpp emits: `[1,2]` rank-materializes,
  // `1 to 3 by 2` is #RANGE_LIST, `x ?? 0` is #OPT_COALESCE, and
  // `none` is the empty-Option ref.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tl\t-\n"
                            "sig\tdef\tl\t0\t( ) : Cell\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t1\n"
                            "tok\tComma\t,\n"
                            "tok\tInteger\t2\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRangeAndCoalesce) {
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t0\t( ) : Cell\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tInteger\t1\n"
                            "tok\tKeyword\tto\n"
                            "tok\tInteger\t3\n"
                            "tok\tKeyword\tby\n"
                            "tok\tInteger\t2\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeLetBinding) {
  // `let x := 1 + 2` binds x to the Add output slot; `return x * 3`
  // resolves x through env and emits Mul(slot, 3). The let's extent
  // opens with its own `:=` — fragBody strips through the first
  // Assign tok so the RHS parses as an expression.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\tx\t0\t:= 1 + 2\n"
                            "tok\tAssign\t:=\n"
                            "tok\tInteger\t1\n"
                            "op\t0\t#ADD\t+\n"
                            "tok\tInteger\t2\n"
                            "tok\tNewline\t\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tIdentifier\tx\n"
                            "op\t2\t#MUL\t*\n"
                            "tok\tInteger\t3\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRefusesVerbStatement) {
  // `stop x` is a stmt record whose extent is a clause, not an
  // expression — the materializer refuses it by keyword rather than
  // parsing `x` as the fragment result.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tstop\tstop\t1\t-\t0\tx\n"
                            "tok\tIdentifier\tx\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("stop"), std::string::npos) << result.error;
}

TEST(VagentExecutorTest, StagedMaterializeBuiltinCalls) {
  // The opcode builtins lower like emitBuiltinCall: str_len→StrLen,
  // min→Min, and byte_at's 0-based surface op becomes the VM's
  // 1-based ByteAt through the Max(-1)/Add(+1) clamp-shift chain.
  // `let`s carry each result into the next call's env slot.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\tn\t0\t:= str_len(\"hi\")\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tstr_len\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tString\t\"hi\"\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "stmt\tlet\tlet\t1\tm\t0\t:= min(n, 3)\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tmin\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tIdentifier\tn\n"
                            "tok\tComma\t,\n"
                            "tok\tInteger\t3\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "tok\tIdentifier\tbyte_at\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tString\t\"xyz\"\n"
                            "tok\tComma\t,\n"
                            "tok\tIdentifier\tm\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeCellBuiltins) {
  // The cell-producing builtins: program()/agent_cell() ref-box the
  // bind-set roots, boot_writer() resolves through ensureBootstrapPair,
  // and make_cell(v) mints through #ZZ_MAKE_CELL/#ZZ_SET_VALUE, returning
  // a reference to the fresh cell — `let c := make_cell(9); c` is the
  // result.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Cell\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\ta\t0\t:= program()\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tprogram\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "stmt\tlet\tlet\t1\tb\t0\t:= agent_cell()\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tagent_cell\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "stmt\tlet\tlet\t1\tw\t0\t:= boot_writer()\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tboot_writer\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "stmt\tlet\tlet\t1\tc\t0\t:= make_cell(9)\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tmake_cell\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tInteger\t9\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "tok\tIdentifier\tc\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeScanBuiltins) {
  // Scan builtins bind arg + a ref-box naming the fragment's unchained
  // Fail op: match→ScanMatch, pos()→1-in ScanPos, tab→ScanTab (impure,
  // so the spec's pure flag must read 0). Result m + p → #ADD.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\tm\t0\t:= match(\"abc\")\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tmatch\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tString\t\"abc\"\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "stmt\tlet\tlet\t1\tp\t0\t:= pos()\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tpos\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "stmt\tlet\tlet\t1\tt\t0\t:= tab(\"xy\")\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\ttab\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tString\t\"xy\"\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tNewline\t\n"
                            "tok\tIdentifier\tm\n"
                            "op\t0\t#ADD\t+\n"
                            "tok\tIdentifier\tp\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRefusesCallForms) {
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const auto tryImage = [&](std::string_view body) {
    const std::string image =
        std::string{"frag\t0\tdecl.fn\tf\t-\nsig\tdef\tf\t0\t( ) : Int\t0\n"
                    "tok\tOpenBrace\t{\n"} +
        std::string{body} + "tok\tCloseBrace\t}\nimage\t1\n";
    const auto manifest = parseStagedManifest(image);
    EXPECT_TRUE(manifest) << manifest.error();
    if (!manifest) return ManifestEmitResult{};
    return materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  };

  // An unknown bare callee is not a builtin — named refusal.
  auto r1 = tryImage("tok\tIdentifier\tfoo\ntok\tOpenParen\t(\n"
                     "tok\tInteger\t1\ntok\tCloseParen\t)\n");
  EXPECT_FALSE(r1.ok);
  EXPECT_NE(r1.error.find("foo"), std::string::npos) << r1.error;

  // `m.g(1)` parses to Call{callee: Access} — member/module calls need
  // the methods/module tables the materializer doesn't carry yet.
  auto r2 = tryImage("tok\tIdentifier\tm\ntok\tDot\t.\n"
                     "tok\tIdentifier\tg\ntok\tOpenParen\t(\n"
                     "tok\tInteger\t1\ntok\tCloseParen\t)\n");
  EXPECT_FALSE(r2.ok);
  EXPECT_NE(r2.error.find("callee"), std::string::npos) << r2.error;
}

TEST(VagentExecutorTest, StagedMaterializeUserCall) {
  // frag0 `def g(x): x + 1` registers first; frag1 `def f(): let a := 5;
  // g(a)` lowers through callTargets — args rank on +d.grab/+d.step,
  // RunCall/RunResume pair, and the let-bound cell spills through a
  // #BIND/#RESOLVE pair since it minted before the callsite.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t0\t( x : Int ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tx\n"
                            "op\t0\t#ADD\t+\n"
                            "tok\tInteger\t1\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t1\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Int\t1\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\ta\t1\t:= 5\n"
                            "tok\tAssign\t:=\n"
                            "tok\tInteger\t5\n"
                            "tok\tNewline\t\n"
                            "tok\tIdentifier\tg\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tIdentifier\ta\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t2\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  ASSERT_EQ(manifest->frags.size(), 2u);

  const auto callee =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(callee.ok) << callee.error;
  ASSERT_TRUE(callee.head.has_value());

  const std::map<std::string, zigzag::CellRef> targets{{"g", *callee.head}};
  const auto caller = materializeFragment(arena, h.ctx.core, h.ctx.vm, meta,
                                          *manifest, 1, &targets);
  ASSERT_TRUE(caller.ok) << caller.error;
  ASSERT_TRUE(caller.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRunCall) {
  // `run(c, [x])` — §6.2's dynamic call: the operand cell names the
  // head at run time, the args list's rank doubles as the staged-args
  // rank, and the same RunCall/RunResume + spill pair emits. `run(c)`
  // stages an empty rank.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image =
      "frag\t0\tdecl.fn\tf\t-\n"
      "sig\tdef\tf\t0\t( c : Code < Int > , x : Int ) : Int\t0\n"
      "tok\tOpenBrace\t{\n"
      "tok\tIdentifier\trun\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\tc\n"
      "tok\tComma\t,\n"
      "tok\tOpenBracket\t[\n"
      "tok\tIdentifier\tx\n"
      "tok\tCloseBracket\t]\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      "frag\t1\tdecl.fn\tg\t-\n"
      "sig\tdef\tg\t0\t( c : Code < Int > ) : Int\t1\n"
      "tok\tOpenBrace\t{\n"
      "tok\tIdentifier\trun\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\tc\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      "image\t2\n";
  const auto manifest = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  ASSERT_EQ(manifest->frags.size(), 2u);
  for (std::size_t i = 0; i < 2; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRunCallRefusals) {
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const auto tryImage = [&](std::string_view callToks) {
    const std::string image =
        std::string{"frag\t0\tdecl.fn\tf\t-\nsig\tdef\tf\t0\t( ) : Int\t0\n"
                    "tok\tOpenBrace\t{\n"} +
        std::string{callToks} + "tok\tCloseBrace\t}\nimage\t1\n";
    const auto manifest = parseStagedManifest(image);
    EXPECT_TRUE(manifest) << manifest.error();
    if (!manifest) return ManifestEmitResult{};
    return materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  };

  // A non-list second operand isn't the staged-args rank.
  auto r1 = tryImage("tok\tIdentifier\trun\ntok\tOpenParen\t(\n"
                     "tok\tInteger\t1\ntok\tComma\t,\n"
                     "tok\tInteger\t2\ntok\tCloseParen\t)\n");
  EXPECT_FALSE(r1.ok);
  EXPECT_NE(r1.error.find("list"), std::string::npos) << r1.error;

  // Three operands exceed run's operand + optional args list.
  auto r2 = tryImage("tok\tIdentifier\trun\ntok\tOpenParen\t(\n"
                     "tok\tInteger\t1\ntok\tComma\t,\n"
                     "tok\tOpenBracket\t[\ntok\tCloseBracket\t]\n"
                     "tok\tComma\t,\ntok\tInteger\t3\ntok\tCloseParen\t)\n");
  EXPECT_FALSE(r2.ok);
  EXPECT_NE(r2.error.find("run"), std::string::npos) << r2.error;
}

TEST(VagentExecutorTest, StagedMaterializeMapMethods) {
  // `m.set("b", 41)` / `m.len()` — std:map's method surface lowers to
  // #MAP_SET (with the P39 marks operand) and #MAP_LEN, receiver
  // prepended. The let-bound Map{…} literal types m as Map.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image =
      "frag\t0\tdecl.fn\tf\t-\n"
      "sig\tdef\tf\t0\t( ) : Int\t0\n"
      "tok\tOpenBrace\t{\n"
      "stmt\tlet\tlet\t1\tm\t0\t:= Map { \"a\" : 1 }\n"
      "tok\tAssign\t:=\n"
      "tok\tIdentifier\tMap\n"
      "tok\tOpenBrace\t{\n"
      "tok\tString\t\"a\"\n"
      "tok\tColon\t:\n"
      "tok\tInteger\t1\n"
      "tok\tCloseBrace\t}\n"
      "tok\tNewline\t\n"
      "stmt\tlet\tlet\t1\tr\t0\t:= m . set ( \"b\" , 41 )\n"
      "tok\tAssign\t:=\n"
      "tok\tIdentifier\tm\n"
      "tok\tDot\t.\n"
      "tok\tIdentifier\tset\n"
      "tok\tOpenParen\t(\n"
      "tok\tString\t\"b\"\n"
      "tok\tComma\t,\n"
      "tok\tInteger\t41\n"
      "tok\tCloseParen\t)\n"
      "tok\tNewline\t\n"
      "tok\tIdentifier\tm\n"
      "tok\tDot\t.\n"
      "tok\tIdentifier\tlen\n"
      "tok\tOpenParen\t(\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      "image\t1\n";
  const auto manifest = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeBareStdlibCalls) {
  // Unqualified exports — `len(m)`/`has(m, "a")` lower to #MAP_LEN /
  // #MAP_HAS like the qualified forms; arity is checked.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( m : Map ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tlen\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tIdentifier\tm\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t1\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t1\t( m : Map ) : Bool\t1\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\thas\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tIdentifier\tm\n"
                            "tok\tComma\t,\n"
                            "tok\tString\t\"a\"\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t2\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  for (std::size_t i = 0; i < 2; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRefusesMapMethodForms) {
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const auto tryImage = [&](std::string_view sig, std::string_view call) {
    const std::string image =
        std::string{"frag\t0\tdecl.fn\tf\t-\nsig\tdef\tf\t0\t"} +
        std::string{sig} + "\t0\ntok\tOpenBrace\t{\n" + std::string{call} +
        "tok\tCloseBrace\t}\nimage\t1\n";
    const auto manifest = parseStagedManifest(image);
    EXPECT_TRUE(manifest) << manifest.error();
    if (!manifest) return ManifestEmitResult{};
    return materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  };

  // Method on a non-Map receiver refuses rather than guess dispatch.
  auto r1 =
      tryImage("( x : Int ) : Int", "tok\tIdentifier\tx\ntok\tDot\t.\n"
                                    "tok\tIdentifier\tlen\ntok\tOpenParen\t(\n"
                                    "tok\tCloseParen\t)\n");
  EXPECT_FALSE(r1.ok);
  EXPECT_NE(r1.error.find("Int base"), std::string::npos) << r1.error;

  // Unknown method names keep the member/module refusal.
  auto r2 =
      tryImage("( m : Map ) : Int", "tok\tIdentifier\tm\ntok\tDot\t.\n"
                                    "tok\tIdentifier\tg\ntok\tOpenParen\t(\n"
                                    "tok\tCloseParen\t)\n");
  EXPECT_FALSE(r2.ok);
  EXPECT_NE(r2.error.find("callee"), std::string::npos) << r2.error;
}

TEST(VagentExecutorTest, StagedMaterializeModuleCalls) {
  // `std:<module>.<export>(args)` — qualified callees whose base
  // Identifier carries ':' need no import record: std:map.len,
  // std:zigzag.make_cell, std:hypertime.depth hit their # host ops.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( m : Map ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tstd:map\n"
                            "tok\tDot\t.\n"
                            "tok\tIdentifier\tlen\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tIdentifier\tm\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t1\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t1\t( ) : Cell\t1\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tstd:zigzag\n"
                            "tok\tDot\t.\n"
                            "tok\tIdentifier\tmake_cell\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tInteger\t7\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t2\tdecl.fn\th\t-\n"
                            "sig\tdef\th\t2\t( v : MicroVersion ) : Int\t2\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tstd:hypertime\n"
                            "tok\tDot\t.\n"
                            "tok\tIdentifier\tdepth\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tIdentifier\tv\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t3\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  for (std::size_t i = 0; i < 3; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRefusesModuleCallForms) {
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const auto tryImage = [&](std::string_view base, std::string_view sym,
                            std::string_view args) {
    const std::string image =
        "frag\t0\tdecl.fn\tf\t-\nsig\tdef\tf\t0\t( ) : Int\t0\n"
        "tok\tOpenBrace\t{\n"
        "tok\tIdentifier\t" +
        std::string{base} + "\ntok\tDot\t.\ntok\tIdentifier\t" +
        std::string{sym} + "\ntok\tOpenParen\t(\n" + std::string{args} +
        "tok\tCloseParen\t)\ntok\tCloseBrace\t}\nimage\t1\n";
    const auto manifest = parseStagedManifest(image);
    EXPECT_TRUE(manifest) << manifest.error();
    if (!manifest) return ManifestEmitResult{};
    return materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  };

  // Unknown module export refuses by qualified name.
  auto r1 = tryImage("std:map", "bogus", "");
  EXPECT_FALSE(r1.ok);
  EXPECT_NE(r1.error.find("std:map.bogus"), std::string::npos) << r1.error;

  // Wrong arity refuses.
  auto r2 = tryImage("std:map", "len",
                     "tok\tIdentifier\tm\n"
                     "tok\tComma\t,\n"
                     "tok\tInteger\t1\n");
  EXPECT_FALSE(r2.ok);
  EXPECT_NE(r2.error.find("takes"), std::string::npos) << r2.error;

  // An `as`-alias base with no import frag carrying it falls to the
  // method dispatch and refuses — aliases resolve only through real
  // `import` records.
  auto r3 = tryImage("zz", "step", "tok\tInteger\t1\n");
  EXPECT_FALSE(r3.ok);
  EXPECT_NE(r3.error.find("callee"), std::string::npos) << r3.error;
}

TEST(VagentExecutorTest, StagedMaterializeImportAliasCalls) {
  // `import std:zigzag as zz` surfaces as a `sym` record whose name is
  // the parser's space-joined decl text; materializeFragment derives
  // moduleAliases from it, so `zz.make_cell(7)` resolves to
  // #ZZ_MAKE_CELL exactly like the qualified form.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "sym\tstd : zigzag as zz\timport\t0\n"
                            "frag\t0\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t0\t( ) : Cell\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tzz\n"
                            "tok\tDot\t.\n"
                            "tok\tIdentifier\tmake_cell\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tInteger\t7\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // The same alias on an unknown export refuses by resolved module.
  const std::string bad  = "sym\tstd : zigzag as zz\timport\t0\n"
                           "frag\t0\tdecl.fn\tg\t-\n"
                           "sig\tdef\tg\t0\t( ) : Int\t0\n"
                           "tok\tOpenBrace\t{\n"
                           "tok\tIdentifier\tzz\n"
                           "tok\tDot\t.\n"
                           "tok\tIdentifier\tbogus\n"
                           "tok\tOpenParen\t(\n"
                           "tok\tCloseParen\t)\n"
                           "tok\tCloseBrace\t}\n"
                           "image\t1\n";
  const auto badManifest = parseStagedManifest(bad);
  ASSERT_TRUE(badManifest) << badManifest.error();
  const auto refused =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *badManifest, 0);
  EXPECT_FALSE(refused.ok);
  EXPECT_NE(refused.error.find("std:zigzag.bogus"), std::string::npos)
      << refused.error;
}

TEST(VagentExecutorTest, StagedMaterializeUserCallRefusals) {
  // With a callTargets map present, a name it doesn't carry still
  // refuses by name — builtins keep precedence, unknowns don't
  // silently become calls.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\th\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tInteger\t1\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const std::map<std::string, zigzag::CellRef> targets{
      {"g", zigzag::CellRef{7}}};
  const auto result = materializeFragment(arena, h.ctx.core, h.ctx.vm, meta,
                                          *manifest, 0, &targets);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("h"), std::string::npos) << result.error;
}

TEST(VagentExecutorTest, StagedMaterializeIndexExprs) {
  // Index dispatch needs the base type: sig params carry it, literal
  // bases infer it. xs[0] on List<Int> → #RANK_AT, s[1..3] on Str →
  // StrSlice with the .. bounds verbatim, [1,2][0] infers List.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( xs : List < Int > ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tIdentifier\txs\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t0\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t1\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t0\t( s : Str ) : Str\t1\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\ts\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t1\n"
                            "tok\tDot\t.\n"
                            "tok\tDot\t.\n"
                            "tok\tInteger\t3\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t2\tdecl.fn\th\t-\n"
                            "sig\tdef\th\t0\t( ) : Int\t2\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t1\n"
                            "tok\tComma\t,\n"
                            "tok\tInteger\t2\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t0\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t3\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  ASSERT_EQ(manifest->frags.size(), 3u);
  for (std::size_t i = 0; i < 3; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRefusesUntypedIndex) {
  // `let p := x + 1` binds p to an Add result — Binary roots infer no
  // type and aren't aliases — so p[0] refuses rather than guess
  // between #RANK_AT/#MAP_GET/StrSlice.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( x : Int ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\tp\t0\t:= x + 1\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tx\n"
                            "op\t0\t#ADD\t+\n"
                            "tok\tInteger\t1\n"
                            "tok\tNewline\t\n"
                            "tok\tIdentifier\tp\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t0\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("untyped"), std::string::npos) << result.error;
}

TEST(VagentExecutorTest, StagedMaterializeLetTypePropagation) {
  // `let p := xs` aliases the param's type head; `let q : List < Int >
  // := xs` carries the declared annotation. Both feed p[0]/q[1] →
  // #RANK_AT under #ADD — before this, aliases stayed untyped.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( xs : List < Int > ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\tp\t0\t:= xs\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\txs\n"
                            "tok\tNewline\t\n"
                            "stmt\tlet\tlet\t1\tq\t0\t:= xs\n"
                            "tok\tColon\t:\n"
                            "tok\tIdentifier\tList\n"
                            "tok\tLess\t<\n"
                            "tok\tIdentifier\tInt\n"
                            "tok\tGreater\t>\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\txs\n"
                            "tok\tNewline\t\n"
                            "tok\tIdentifier\tp\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t0\n"
                            "tok\tCloseBracket\t]\n"
                            "op\t0\t#ADD\t+\n"
                            "tok\tIdentifier\tq\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t1\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeCellsPath) {
  // `cells"…"` prefix literals lower through parseCellsPath + emitCells'
  // op shapes: frag0's `##/d.items` anchors at home; frag1 binds
  // xs := [1,2] (a ref-box) then `$xs/d.items` follows through it;
  // frag2's `##/+d.items%"a"%"b"` creates two literals off home and
  // materializes their ref-boxes as the result rank; frag3's
  // `##/d.items[{+d.flag}]` binds the six-input filtered Linked.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Cell\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tCellsPath\t##/d.items\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t1\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t0\t( ) : Cell\t1\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t1\txs\t1\t:= [1, 2]\n"
                            "tok\tAssign\t:=\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t1\n"
                            "tok\tComma\t,\n"
                            "tok\tInteger\t2\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tNewline\t\n"
                            "tok\tCellsPath\t$xs/d.items\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t2\tdecl.fn\th\t-\n"
                            "sig\tdef\th\t0\t( ) : Cell\t2\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tCellsPath\t##/+d.items%\"a\"%\"b\"\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t3\tdecl.fn\tw\t-\n"
                            "sig\tdef\tw\t0\t( ) : Cell\t3\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tCellsPath\t##/d.items[{+d.flag}]\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t4\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  ASSERT_EQ(manifest->frags.size(), 4u);
  for (std::size_t i = 0; i < 4; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeRefusesCellsPathForms) {
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const auto materialize = [&](std::string_view pathTok) {
    const std::string image = std::string("frag\t0\tdecl.fn\tf\t-\n") +
                              "sig\tdef\tf\t0\t( ) : Cell\t0\n" +
                              "tok\tOpenBrace\t{\n" + "tok\tCellsPath\t" +
                              std::string(pathTok) + "\n" +
                              "tok\tCloseBrace\t}\n" + "image\t1\n";
    const auto manifest = parseStagedManifest(image);
    EXPECT_TRUE(manifest) << manifest.error();
    if (!manifest) return ManifestEmitResult{};
    return materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  };
  { // A literal-cell anchor names a source-arena id — arena-dependent,
    // so it stays a named refusal.
    const auto r = materialize("12345/d.items");
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("literal-cell"), std::string::npos) << r.error;
  }
  { // An unbound $ anchor refuses rather than guess a subject.
    const auto r = materialize("$missing/d.items");
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("unbound"), std::string::npos) << r.error;
  }
}

TEST(VagentExecutorTest, StagedMaterializeNoneLiteral) {
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tn\t-\n"
                            "sig\tdef\tn\t0\t( ) : Opt < Cell >\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tKeyword\tnone\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeTupleExprs) {
  // `(a, b)` / `(a,)` — the Tuple production rank-materializes like a
  // list literal (compiler.cpp's shared emitSequence arm); `t[0]`
  // dispatches the rank ops on the Tuple type head. `()` is the Unit
  // literal — an unwritten cell, matching cells_->unit's discipline.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Tuple\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tInteger\t1\n"
                            "tok\tComma\t,\n"
                            "tok\tString\t\"a\"\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t1\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t1\t( x : Int ) : Int\t1\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tIdentifier\tx\n"
                            "tok\tComma\t,\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tOpenBracket\t[\n"
                            "tok\tInteger\t0\n"
                            "tok\tCloseBracket\t]\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t2\tdecl.fn\th\t-\n"
                            "sig\tdef\th\t2\t( ) : Unit\t2\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t3\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  for (std::size_t i = 0; i < 3; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST(VagentExecutorTest, StagedMaterializeIfExprs) {
  // `if c then a else b` lowers through compiler.cpp's Choice/ChoiceDepth/
  // Cut/gate shape: Choice binds the else entry, Branch routes truthy
  // conds to Cut→then-entry and falsy to Jump(Fail) backtracking into
  // the else arm; both arms Value-converge into a shared result cell
  // and the else end-Jump defers to the next minted op.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image =
      "frag\t0\tdecl.fn\tf\t-\n"
      "sig\tdef\tf\t0\t( c : Bool ) : Int\t0\n"
      "tok\tOpenBrace\t{\n"
      "stmt\tlet\tlet\t0\tx\t0\t:= if c then 1 else 2\n"
      "tok\tAssign\t:=\n"
      "tok\tKeyword\tif\n"
      "tok\tIdentifier\tc\n"
      "tok\tKeyword\tthen\n"
      "tok\tInteger\t1\n"
      "tok\tKeyword\telse\n"
      "tok\tInteger\t2\n"
      "tok\tNewline\t\n"
      "tok\tIdentifier\tx\n"
      "tok\tCloseBrace\t}\n"
      "frag\t1\tdecl.fn\tg\t-\n"
      "sig\tdef\tg\t1\t( c : Bool ) : Int\t1\n"
      "tok\tOpenBrace\t{\n"
      "tok\tKeyword\tif\n"
      "tok\tIdentifier\tc\n"
      "tok\tKeyword\tthen\n"
      "tok\tInteger\t10\n"
      "tok\tKeyword\telse\n"
      "tok\tInteger\t20\n"
      "tok\tCloseBrace\t}\n"
      // Nested `if` in the then arm — the inner if's join flushes at
      // the outer arm's Value mint; dangling-else binds inner.
      "frag\t2\tdecl.fn\th\t-\n"
      "sig\tdef\th\t2\t( c : Bool ) : Int\t2\n"
      "tok\tOpenBrace\t{\n"
      "tok\tKeyword\tif\n"
      "tok\tIdentifier\tc\n"
      "tok\tKeyword\tthen\n"
      "tok\tKeyword\tif\n"
      "tok\tIdentifier\tc\n"
      "tok\tKeyword\tthen\n"
      "tok\tInteger\t1\n"
      "tok\tKeyword\telse\n"
      "tok\tInteger\t2\n"
      "tok\tKeyword\telse\n"
      "tok\tInteger\t3\n"
      "tok\tCloseBrace\t}\n"
      // The if's result feeds a later op — its deferred join must land
      // on the Add, not inside the arm.
      "frag\t3\tdecl.fn\tk\t-\n"
      "sig\tdef\tk\t3\t( c : Bool ) : Int\t3\n"
      "tok\tOpenBrace\t{\n"
      "stmt\tlet\tlet\t3\tx\t3\t:= if c then 1 else 2\n"
      "tok\tAssign\t:=\n"
      "tok\tKeyword\tif\n"
      "tok\tIdentifier\tc\n"
      "tok\tKeyword\tthen\n"
      "tok\tInteger\t1\n"
      "tok\tKeyword\telse\n"
      "tok\tInteger\t2\n"
      "tok\tNewline\t\n"
      "tok\tIdentifier\tx\n"
      "op\t0\t#ADD\t+\n"
      "tok\tInteger\t10\n"
      "tok\tCloseBrace\t}\n"
      // `if` nested in the *else* arm — the inner if's first mint
      // (ChoiceDepth) claims the outer else's entry capture, and the
      // inner join flushes at the outer else's Value mint.
      "frag\t4\tdecl.fn\tm\t-\n"
      "sig\tdef\tm\t4\t( c : Bool ) : Int\t4\n"
      "tok\tOpenBrace\t{\n"
      "tok\tKeyword\tif\n"
      "tok\tIdentifier\tc\n"
      "tok\tKeyword\tthen\n"
      "tok\tInteger\t10\n"
      "tok\tKeyword\telse\n"
      "tok\tKeyword\tif\n"
      "tok\tIdentifier\tc\n"
      "tok\tKeyword\tthen\n"
      "tok\tInteger\t1\n"
      "tok\tKeyword\telse\n"
      "tok\tInteger\t2\n"
      "tok\tCloseBrace\t}\n"
      "image\t5\n";
  const auto manifest = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  std::vector<zigzag::CellRef> heads;
  for (std::size_t i = 0; i < 5; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
    heads.push_back(*result.head);
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // Run both arms: truthy conds take `then`, falsy backtrack into
  // `else`. frag2's then-nested if yields 1/3 and frag4's else-nested
  // 10/2 (inner else unreachable for a single c); frag3's `x + 10`
  // proves the join reaches Add.
  for (const auto &[head, wantT, wantF] :
       std::vector<std::tuple<zigzag::CellRef, std::int64_t, std::int64_t>>{
           {heads[0], 1, 2},
           {heads[1], 10, 20},
           {heads[2], 1, 3},
           {heads[3], 11, 12},
           {heads[4], 10, 2}}) {
    const auto t = meta.runFragment(head, {std::int64_t{1}});
    ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
    ASSERT_TRUE(t.produced);
    ASSERT_TRUE(t.result.has_value());
    EXPECT_EQ(std::get<std::int64_t>(*t.result), wantT);
    const auto f = meta.runFragment(head, {std::int64_t{0}});
    ASSERT_EQ(f.refusal, MetaRunOutcome::Refusal::None) << f.detail;
    ASSERT_TRUE(f.produced);
    ASSERT_TRUE(f.result.has_value());
    EXPECT_EQ(std::get<std::int64_t>(*f.result), wantF);
  }
}

TEST(VagentExecutorTest, StagedMaterializeGoalOperators) {
  // `a | b` — compiler.cpp's alternation arm: Choice binds the right
  // arm's entry as its backtrack alternative; the left arm runs inline
  // and Value-writes the shared result, its end-Jump deferring to the
  // continuation. Bool-typed arms gate on truthiness — a falsy gate
  // Jump(Fails) back into the alternative. `a & b` — conjunction: no
  // Choice, gated sides fail outward, the result is the right value.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image =
      // Left arm fails (none? soft-unwrap) — backtrack into the right.
      "frag\t0\tdecl.fn\tf\t-\n"
      "sig\tdef\tf\t0\t( x : Int ) : Int\t0\n"
      "tok\tOpenBrace\t{\n"
      "tok\tKeyword\tnone\n"
      "tok\tScan\t?\n"
      "tok\tAlternation\t|\n"
      "tok\tInteger\t42\n"
      "tok\tCloseBrace\t}\n"
      // Left literal succeeds — the failing right arm never runs.
      "frag\t1\tdecl.fn\tg\t-\n"
      "sig\tdef\tg\t1\t( x : Int ) : Int\t1\n"
      "tok\tOpenBrace\t{\n"
      "tok\tInteger\t7\n"
      "tok\tAlternation\t|\n"
      "tok\tOpenParen\t(\n"
      "tok\tKeyword\tnone\n"
      "tok\tScan\t?\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      // Nested alternation — the inner Choice exhausts, the outer's
      // alternative still answers.
      "frag\t2\tdecl.fn\th\t-\n"
      "sig\tdef\th\t2\t( x : Int ) : Int\t2\n"
      "tok\tOpenBrace\t{\n"
      "tok\tOpenParen\t(\n"
      "tok\tKeyword\tnone\n"
      "tok\tScan\t?\n"
      "tok\tAlternation\t|\n"
      "tok\tKeyword\tnone\n"
      "tok\tScan\t?\n"
      "tok\tCloseParen\t)\n"
      "tok\tAlternation\t|\n"
      "tok\tInteger\t2\n"
      "tok\tCloseBrace\t}\n"
      // Bool-typed left gates: falsy fails into the right arm's 5,
      // truthy yields the Bool itself (result type is `Any`).
      "frag\t3\tdecl.fn\tk\t-\n"
      "sig\tdef\tk\t3\t( flag : Bool ) : Any\t3\n"
      "tok\tOpenBrace\t{\n"
      "stmt\tlet\tlet\t3\tr\t3\t:= flag | 5\n"
      "tok\tAssign\t:=\n"
      "tok\tIdentifier\tflag\n"
      "tok\tAlternation\t|\n"
      "tok\tInteger\t5\n"
      "tok\tNewline\t\n"
      "tok\tIdentifier\tr\n"
      "tok\tCloseBrace\t}\n"
      // Conjunction sequencing — the result is the right side's value.
      "frag\t4\tdecl.fn\tm\t-\n"
      "sig\tdef\tm\t4\t( x : Int ) : Int\t4\n"
      "tok\tOpenBrace\t{\n"
      "tok\tInteger\t2\n"
      "tok\tAmpersand\t&\n"
      "tok\tInteger\t3\n"
      "tok\tCloseBrace\t}\n"
      // Gated left: falsy fails the whole `&` (no Choice of its own).
      "frag\t5\tdecl.fn\tn\t-\n"
      "sig\tdef\tn\t5\t( flag : Bool ) : Int\t5\n"
      "tok\tOpenBrace\t{\n"
      "tok\tIdentifier\tflag\n"
      "tok\tAmpersand\t&\n"
      "tok\tInteger\t7\n"
      "tok\tCloseBrace\t}\n"
      // A `&` as `|`'s right arm — the arm-entry capture must survive
      // the conjunction's own (absent) gate.
      "frag\t6\tdecl.fn\tp\t-\n"
      "sig\tdef\tp\t6\t( x : Int ) : Int\t6\n"
      "tok\tOpenBrace\t{\n"
      "tok\tKeyword\tnone\n"
      "tok\tScan\t?\n"
      "tok\tAlternation\t|\n"
      "tok\tOpenParen\t(\n"
      "tok\tInteger\t7\n"
      "tok\tAmpersand\t&\n"
      "tok\tInteger\t8\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      // Gated `&` inside `|`'s right arm: truthy yields 9, falsy
      // exhausts the alternation into a VmFault.
      "frag\t7\tdecl.fn\tq\t-\n"
      "sig\tdef\tq\t7\t( flag : Bool ) : Int\t7\n"
      "tok\tOpenBrace\t{\n"
      "tok\tKeyword\tnone\n"
      "tok\tScan\t?\n"
      "tok\tAlternation\t|\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\tflag\n"
      "tok\tAmpersand\t&\n"
      "tok\tInteger\t9\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      // `&&` is not an operator — the pair must not rebuild as `&`.
      "frag\t8\tdecl.fn\tbad\t-\n"
      "sig\tdef\tbad\t8\t( x : Int ) : Int\t8\n"
      "tok\tOpenBrace\t{\n"
      "tok\tInteger\t1\n"
      "tok\tAmpersand\t&\n"
      "tok\tAmpersand\t&\n"
      "tok\tInteger\t2\n"
      "tok\tCloseBrace\t}\n"
      "image\t9\n";
  const auto manifest = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  std::vector<zigzag::CellRef> heads;
  for (std::size_t i = 0; i < 9; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    if (i == 8) {
      EXPECT_FALSE(result.ok) << "frag 8 must refuse: && is not an operator";
      continue;
    }
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
    heads.push_back(*result.head);
  }
  ASSERT_EQ(heads.size(), 8u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  const auto runInt = [&](std::size_t i, std::int64_t arg, std::int64_t want) {
    const auto t = meta.runFragment(heads[i], {arg});
    ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
    ASSERT_TRUE(t.produced);
    ASSERT_TRUE(t.result.has_value());
    EXPECT_EQ(std::get<std::int64_t>(*t.result), want) << "frag " << i;
  };
  runInt(0, 0, 42); // none? fails → right arm
  runInt(1, 0, 7);  // left literal wins; failing right never runs
  runInt(2, 0, 2);  // inner choice exhausts → outer alternative
  runInt(4, 0, 3);  // `&` yields the right value
  runInt(5, 1, 7);  // gated `&` truthy → right value
  runInt(6, 0, 8);  // `&` as `|`'s right arm
  runInt(7, 1, 9);  // gated `&` truthy inside `|`

  // frag3: Bool-gated alternation — falsy flag takes the right arm's
  // Int 5; truthy yields the flag's own Bool value (params hold the
  // arg's CellValue, so pass real bools to see a bool result).
  {
    const auto f = meta.runFragment(heads[3], {false});
    ASSERT_EQ(f.refusal, MetaRunOutcome::Refusal::None) << f.detail;
    ASSERT_TRUE(f.result.has_value());
    EXPECT_EQ(std::get<std::int64_t>(*f.result), 5);
    const auto t = meta.runFragment(heads[3], {true});
    ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
    ASSERT_TRUE(t.result.has_value());
    EXPECT_TRUE(std::get<bool>(*t.result));
  }

  // frag5/frag7 falsy: the `&` gate fails with no choice of its own —
  // frag5 outright, frag7 after the alternation's alternative also
  // fails. Both surface as VmFault.
  for (const auto i : {5, 7}) {
    const auto f = meta.runFragment(heads[i], {std::int64_t{0}});
    EXPECT_EQ(f.refusal, MetaRunOutcome::Refusal::VmFault)
        << "frag " << i << ": " << f.detail;
  }
}

TEST(VagentExecutorTest, StagedMaterializeScanChoice) {
  // `s ? e` — compiler.cpp's scan-choice arm: ScanPush plants a cursor
  // on the subject, ChoiceDepth snapshots the depth for the committing
  // Cut, Choice binds the fail-side ScanPop as its alternative; the
  // right arm runs inline and success reaches ScanPop→Cut→continuation
  // while failure backtracks into popFail's ScanPop→Jump(Fail).
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image =
      // Right arm succeeds outright — the scan machinery still wraps it.
      "frag\t0\tdecl.fn\tf\t-\n"
      "sig\tdef\tf\t0\t( s : Str ) : Int\t0\n"
      "tok\tOpenBrace\t{\n"
      "tok\tIdentifier\ts\n"
      "tok\tScan\t?\n"
      "tok\tInteger\t7\n"
      "tok\tCloseBrace\t}\n"
      // Right arm fails — popFail pops the cursor and fails outward.
      "frag\t1\tdecl.fn\tg\t-\n"
      "sig\tdef\tg\t1\t( s : Str ) : Int\t1\n"
      "tok\tOpenBrace\t{\n"
      "tok\tIdentifier\ts\n"
      "tok\tScan\t?\n"
      "tok\tOpenParen\t(\n"
      "tok\tKeyword\tnone\n"
      "tok\tScan\t?\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      // The stdlib shape: `line ? (tab(upto("b")) | "")` — a real
      // scan goal with an alternation fallback inside the `?`.
      "frag\t2\tdecl.fn\th\t-\n"
      "sig\tdef\th\t2\t( line : Str ) : Str\t2\n"
      "tok\tOpenBrace\t{\n"
      "tok\tIdentifier\tline\n"
      "tok\tScan\t?\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\ttab\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\tupto\n"
      "tok\tOpenParen\t(\n"
      "tok\tString\t\"b\"\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseParen\t)\n"
      "tok\tAlternation\t|\n"
      "tok\tString\t\"\"\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      // Same scan on a subject with no "b" — upto fails, the `|`
      // fallback yields "" and the `?` still commits.
      "frag\t3\tdecl.fn\tk\t-\n"
      "sig\tdef\tk\t3\t( line : Str ) : Str\t3\n"
      "tok\tOpenBrace\t{\n"
      "tok\tIdentifier\tline\n"
      "tok\tScan\t?\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\ttab\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\tupto\n"
      "tok\tOpenParen\t(\n"
      "tok\tString\t\"b\"\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseParen\t)\n"
      "tok\tAlternation\t|\n"
      "tok\tString\t\"\"\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseBrace\t}\n"
      // `?` as the `|`'s left arm: success yields the scan slice, and
      // a failing scan unwinds through popFail into the alternation's
      // own Choice — the `?`'s ChoiceDepth/Cut must not leak.
      "frag\t4\tdecl.fn\tm\t-\n"
      "sig\tdef\tm\t4\t( line : Str ) : Str\t4\n"
      "tok\tOpenBrace\t{\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\tline\n"
      "tok\tScan\t?\n"
      "tok\tIdentifier\ttab\n"
      "tok\tOpenParen\t(\n"
      "tok\tIdentifier\tupto\n"
      "tok\tOpenParen\t(\n"
      "tok\tString\t\"b\"\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseParen\t)\n"
      "tok\tCloseParen\t)\n"
      "tok\tAlternation\t|\n"
      "tok\tString\t\"FB\"\n"
      "tok\tCloseBrace\t}\n"
      "image\t5\n";
  const auto manifest = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  std::vector<zigzag::CellRef> heads;
  for (std::size_t i = 0; i < 5; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
    heads.push_back(*result.head);
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  {
    const auto t = meta.runFragment(heads[0], {std::string{"abc"}});
    ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
    ASSERT_TRUE(t.result.has_value());
    EXPECT_EQ(std::get<std::int64_t>(*t.result), 7);
  }
  {
    const auto f = meta.runFragment(heads[1], {std::string{"abc"}});
    EXPECT_EQ(f.refusal, MetaRunOutcome::Refusal::VmFault) << f.detail;
  }
  // "aXbYc" — upto("b") yields position 3; tab slices pos 1→3 = "aX".
  {
    const auto t = meta.runFragment(heads[2], {std::string{"aXbYc"}});
    ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
    ASSERT_TRUE(t.result.has_value());
    EXPECT_EQ(std::get<std::string>(*t.result), "aX");
  }
  // "aXc" — no "b"; upto fails into the `|` fallback "".
  {
    const auto t = meta.runFragment(heads[3], {std::string{"aXc"}});
    ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
    ASSERT_TRUE(t.result.has_value());
    EXPECT_EQ(std::get<std::string>(*t.result), "");
  }
  // frag4: `(line ? tab(upto("b"))) | "FB"` — "aXbYc" takes the scan
  // arm ("aX"); "aXc" fails the scan, popFail unwinds into the `|`'s
  // Choice, and the fallback "FB" commits.
  {
    const auto t = meta.runFragment(heads[4], {std::string{"aXbYc"}});
    ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
    ASSERT_TRUE(t.result.has_value());
    EXPECT_EQ(std::get<std::string>(*t.result), "aX");
  }
  {
    const auto t = meta.runFragment(heads[4], {std::string{"aXc"}});
    ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
    ASSERT_TRUE(t.result.has_value());
    EXPECT_EQ(std::get<std::string>(*t.result), "FB");
  }
}

TEST(VagentExecutorTest, StagedMaterializeSafeNav) {
  // `base?.field` lowers compiler.cpp's emitOptOp gate: #OPT_IS_SOME
  // feeds a Branch; falsy spins into a none-arm Value, truthy refs the
  // #OPT_UNWRAP→Find some-arm — both Value-converge a shared result.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "stmt\tlet\tlet\t0\tr\t0\t:= { v : 42 }\n"
                            "tok\tAssign\t:=\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tIdentifier\tv\n"
                            "tok\tColon\t:\n"
                            "tok\tInteger\t42\n"
                            "tok\tCloseBrace\t}\n"
                            "tok\tNewline\t\n"
                            "stmt\tlet\tlet\t0\tx\t0\t:= r?.v\n"
                            "tok\tAssign\t:=\n"
                            "tok\tIdentifier\tr\n"
                            "tok\tScan\t?\n"
                            "tok\tDot\t.\n"
                            "tok\tIdentifier\tv\n"
                            "tok\tNewline\t\n"
                            "tok\tIdentifier\tx\n"
                            "tok\tCloseBrace\t}\n"
                            "frag\t1\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t1\t( ) : Opt\t1\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\tnone\n"
                            "tok\tScan\t?\n"
                            "tok\tDot\t.\n"
                            "tok\tIdentifier\tv\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t2\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  std::vector<zigzag::CellRef> heads;
  for (std::size_t i = 0; i < 2; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
    heads.push_back(*result.head);
  }
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // frag0's record base is some → the unwrap/Find arm yields 42;
  // frag1's none base takes the none arm → the canonical noneCell ref.
  const auto t = meta.runFragment(heads[0], {});
  ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
  ASSERT_TRUE(t.produced);
  ASSERT_TRUE(t.result.has_value());
  const auto *const tInt = std::get_if<std::int64_t>(&*t.result);
  ASSERT_NE(tInt, nullptr) << "got variant " << t.result->index();
  EXPECT_EQ(*tInt, 42);
  const auto f = meta.runFragment(heads[1], {});
  ASSERT_EQ(f.refusal, MetaRunOutcome::Refusal::None) << f.detail;
  ASSERT_TRUE(f.produced);
  ASSERT_TRUE(f.result.has_value());
  // none is a reference to the canonical none cell.
  const auto *const fRef =
      std::get_if<zigzag::vortex::CellReference>(&*f.result);
  ASSERT_NE(fRef, nullptr) << "got variant " << f.result->index();
  EXPECT_EQ(fRef->cell, h.ctx.core.noneCell());
}

TEST(VagentExecutorTest, StagedMaterializePostfixUnwraps) {
  // `expr?` soft unwrap gates #OPT_UNWRAP on #OPT_IS_SOME against the
  // fragment Fail — none backtracks to VmFault with no choice point.
  // `expr!` hard unwrap refuses: its #OPT_IS_SOME precondition clause
  // is a contract op-graph, which the v1 validator rejects.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image =
      "frag\t0\tdecl.fn\tf\t-\n"
      "sig\tdef\tf\t0\t( ) : Int\t0\n"
      "tok\tOpenBrace\t{\n"
      // `{v:7}?.v?` — SafeNav then soft unwrap chained postfix.
      "tok\tOpenBrace\t{\n"
      "tok\tIdentifier\tv\n"
      "tok\tColon\t:\n"
      "tok\tInteger\t7\n"
      "tok\tCloseBrace\t}\n"
      "tok\tScan\t?\n"
      "tok\tDot\t.\n"
      "tok\tIdentifier\tv\n"
      "tok\tScan\t?\n"
      "tok\tCloseBrace\t}\n"
      "frag\t1\tdecl.fn\tg\t-\n"
      "sig\tdef\tg\t1\t( ) : Opt\t1\n"
      "tok\tOpenBrace\t{\n"
      "tok\tKeyword\tnone\n"
      "tok\tScan\t?\n"
      "tok\tCloseBrace\t}\n"
      "frag\t2\tdecl.fn\th\t-\n"
      "sig\tdef\th\t2\t( ) : Opt\t2\n"
      "tok\tOpenBrace\t{\n"
      "tok\tKeyword\tnone\n"
      "tok\tBang\t!\n"
      "tok\tCloseBrace\t}\n"
      "image\t3\n";
  const auto manifest = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  std::vector<zigzag::CellRef> heads;
  for (std::size_t i = 0; i < 2; ++i) {
    const auto result =
        materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, i);
    ASSERT_TRUE(result.ok) << "frag " << i << ": " << result.error;
    ASSERT_TRUE(result.head.has_value());
    heads.push_back(*result.head);
  }
  // frag2's `none!` refuses by name — contract op-graphs are out of
  // v1 scope, and the bare #OPT_UNWRAP_HARD degrade would be wrong.
  const auto hard =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 2);
  ASSERT_FALSE(hard.ok);
  EXPECT_NE(hard.error.find("hard unwrap"), std::string::npos) << hard.error;
  EXPECT_EQ(arena.outstandingMarks(), 0u);

  // Some-path unwrap produces its payload.
  const auto t = meta.runFragment(heads[0], {});
  ASSERT_EQ(t.refusal, MetaRunOutcome::Refusal::None) << t.detail;
  ASSERT_TRUE(t.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*t.result), 7);
  // None-path soft unwrap fails the goal — VmFault with no choice point.
  const auto g = meta.runFragment(heads[1], {});
  EXPECT_EQ(g.refusal, MetaRunOutcome::Refusal::VmFault) << g.detail;
}

TEST(VagentExecutorTest, StagedMaterializeRefusesBadLiterals) {
  // Out-of-range integers and non-Integer literal kinds refuse by
  // name rather than silently degrading to a wrong-typed cell.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const auto tryLiteral = [&](std::string_view kind, std::string_view text) {
    const std::string image =
        "frag\t0\tdecl.fn\tf\t-\nsig\tdef\tf\t0\t( ) : Int\t0\n"
        "tok\tOpenBrace\t{\n"
        "tok\t" +
        std::string{kind} + "\t" + std::string{text} +
        "\n"
        "tok\tCloseBrace\t}\nimage\t1\n";
    const auto manifest = parseStagedManifest(image);
    EXPECT_TRUE(manifest) << manifest.error();
    if (!manifest) return ManifestEmitResult{};
    return materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  };

  // int64 max + 1 overflows — refuse, don't wrap.
  auto r1 = tryLiteral("Integer", "9223372036854775808");
  EXPECT_FALSE(r1.ok);
  EXPECT_NE(r1.error.find("out of range"), std::string::npos) << r1.error;

  // A Float tok parses as Literal but has no scalar lowering yet.
  auto r2 = tryLiteral("Float", "1.5");
  EXPECT_FALSE(r2.ok);
  EXPECT_NE(r2.error.find("literal"), std::string::npos) << r2.error;
}

TEST(VagentExecutorTest, StagedMaterializeRefusesUnsupportedExpr) {
  // A call in the result position has no opcode mapping yet — the
  // materializer refuses with a named error instead of emitting wrong
  // bytecode.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tg\t-\n"
                            "sig\tdef\tg\t0\t( ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tIdentifier\th\n"
                            "tok\tOpenParen\t(\n"
                            "tok\tInteger\t1\n"
                            "tok\tCloseParen\t)\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("call"), std::string::npos);
}

TEST(VagentExecutorTest, StagedSignatureParsesShapes) {
  // parseSignatureText reads the sig record's space-joined text into
  // the three shapes the assembler produces: def parameter lists,
  // var type annotations, and implements/uses name lists.
  {
    const auto sig = parseSignatureText("( x : Int ) : Int");
    EXPECT_EQ(sig.shape, SigShape::Params);
    ASSERT_EQ(sig.params.size(), 1u);
    EXPECT_EQ(sig.params[0].name, "x");
    EXPECT_EQ(sig.params[0].type, "Int");
    EXPECT_EQ(sig.type, "Int");
  }
  {
    // Commas inside generic brackets don't split params; the type
    // keeps its space-joined spelling.
    const auto sig =
        parseSignatureText("( a : Int , b : Opt < Cell > ) : Bool");
    EXPECT_EQ(sig.shape, SigShape::Params);
    ASSERT_EQ(sig.params.size(), 2u);
    EXPECT_EQ(sig.params[1].name, "b");
    EXPECT_EQ(sig.params[1].type, "Opt < Cell >");
    EXPECT_EQ(sig.type, "Bool");
  }
  {
    const auto sig = parseSignatureText("( m : Map < K , V > )");
    EXPECT_EQ(sig.shape, SigShape::Params);
    ASSERT_EQ(sig.params.size(), 1u);
    EXPECT_EQ(sig.params[0].type, "Map < K , V >");
    EXPECT_EQ(sig.type, "");
  }
  {
    const auto sig = parseSignatureText(": Int");
    EXPECT_EQ(sig.shape, SigShape::Type);
    EXPECT_EQ(sig.type, "Int");
    EXPECT_TRUE(sig.params.empty());
  }
  {
    const auto sig = parseSignatureText("implements I , J");
    EXPECT_EQ(sig.shape, SigShape::Names);
    EXPECT_EQ(sig.keyword, "implements");
    ASSERT_EQ(sig.names.size(), 2u);
    EXPECT_EQ(sig.names[0], "I");
    EXPECT_EQ(sig.names[1], "J");
  }
  {
    // ` : ` inside a name group collapses back to `:` — the assembler's
    // space-join turns std:meta into `std : meta`.
    const auto sig = parseSignatureText("uses std : meta , Foo");
    EXPECT_EQ(sig.shape, SigShape::Names);
    EXPECT_EQ(sig.keyword, "uses");
    ASSERT_EQ(sig.names.size(), 2u);
    EXPECT_EQ(sig.names[0], "std:meta");
    EXPECT_EQ(sig.names[1], "Foo");
  }
  {
    // Handler tails, unbalanced parens, and malformed params all stay
    // Other with the raw text preserved.
    for (const char *text :
         {"as a where p", "( x : Int", "( x )", "", "( x : Int ) where p"}) {
      const auto sig = parseSignatureText(text);
      EXPECT_EQ(sig.shape, SigShape::Other) << text;
      EXPECT_EQ(sig.text, text);
    }
  }
}

TEST(VagentExecutorTest, MemberDefSpineLetFeedsMetaVerbArg) {
  ExecutorHarness h;
  VagentExecutor exec;
  auto &arena = h.ctx.arena;
  // §5.2: a spine-let passed as a meta verb's positional arg must marshal
  // as its shared value cell, not the "ident" name-channel — otherwise the
  // verb sees the bare name "x" instead of 5. `let c := make_cell(x)` lands
  // the minted cell's ref on agent var `c` (the result/out binding); deref
  // it to read the value make_cell actually received: 5 proves the value
  // channel, "x" would mean the name-channel leaked through.
  const auto image = h.lower("module demo\nimport std:meta\nevent Boot\n"
                             "agent A {\n"
                             "  on Boot { go() }\n"
                             "  def go() {\n"
                             "    let x := 5\n"
                             "    let c := make_cell(x)\n"
                             "  }\n"
                             "}");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Boot"), h.ctx));
  // make_cell answers a reference to the minted cell.
  const auto rec = varsRecord(arena, h.ctx.core, image->agentCell, "c", false);
  ASSERT_TRUE(rec) << "make_cell result did not bind agent var c";
  const auto holder =
      arena.linked(*rec, h.ctx.core.dims().values, DimVector::POS);
  ASSERT_TRUE(holder);
  const auto minted = arena.handleTarget(*holder);
  ASSERT_TRUE(minted) << "agent var c holds no cell reference";
  const auto content = arena.asInt64(*minted).value_or(-999);
  EXPECT_EQ(content, 5);
}

TEST(VagentExecutorTest, LetBoundMetaCallResolvesInGuardHead) {
  // `let d := dim_named(...)` binds d as an Opt<Cell> agent-var result.
  // A spine `if` lowers its condition to a guard head — a separate
  // fragment that must resolve d through the spine frame. Before the
  // let-bound meta result registered a state-side binding, d was
  // unbound there even though the host step wrote it at run time.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nimport std:meta\nevent Tick\n"
                             "agent A {\n  var hits: Int := 0\n"
                             "  on Tick {\n"
                             "    let d := dim_named(\"d.step\")\n"
                             "    if d != none then {\n"
                             "      hits := hits + 1\n"
                             "    }\n  }\n}\n");
  ASSERT_TRUE(image);
  ASSERT_TRUE(exec(h.execution("Tick"), h.ctx));
  EXPECT_EQ(h.varInt(image->agentCell, "hits").value_or(-1), 1);
}

TEST(VagentExecutorTest, LetBoundMetaCallsLowerAcrossDefSpine) {
  // fragment.vagent's build_and_register shape: two `let x := <meta>`
  // locals — Opt<Cell> then Bool — each referenced by a later guarded
  // spine member. Both must register a binding or the guard heads that
  // read them come out unbound.
  ExecutorHarness h;
  const auto image =
      h.lower("module demo\nimport std:meta\n"
              "agent A {\n"
              "  def build_and_register(spec: Cell): Opt<Cell> {\n"
              "    let head := build_fragment(spec)\n"
              "    if head != none then {\n"
              "      let h := head!\n"
              "      let val := validate(h)\n"
              "      if val == true then {\n"
              "        register(h)\n"
              "        head\n"
              "      } else {\n"
              "        none\n"
              "      }\n"
              "    } else {\n"
              "      none\n"
              "    }\n"
              "  }\n"
              "}\n");
  ASSERT_TRUE(image);
}

TEST(VagentExecutorTest, MultiAgentLowersSharedDirectoryAndPerAgentVars) {
  // Two `agent` decls lower into one image: each mints its own member
  // cell appended to the program's shared directory, the first stays
  // the primary image.agentCell, and each agent's `var` files under its
  // own owner cell — never the sibling's. coordinator.vagent's shape.
  ExecutorHarness h;
  const auto image = h.lower("module demo\n"
                             "agent Worker {\n"
                             "  var count: Int := 3\n"
                             "}\n"
                             "agent Boss {\n"
                             "  var seen: Int := 9\n"
                             "}\n");
  ASSERT_TRUE(image);
  ASSERT_EQ(image->agents.size(), 2u);
  EXPECT_EQ(image->agentCell, image->agents[0]);
  EXPECT_NE(image->agents[1], image->agentCell);
  // Each var resolves through its own agent's vars record.
  EXPECT_EQ(h.varInt(image->agents[0], "count"), 3);
  EXPECT_EQ(h.varInt(image->agents[1], "seen"), 9);
  EXPECT_FALSE(h.varInt(image->agents[0], "seen").has_value());
  EXPECT_FALSE(h.varInt(image->agents[1], "count").has_value());
}

TEST(VagentExecutorTest, TurnResolvesAgentAcrossModuleDirectories) {
  // Each lowerProgram mints its own directory on home+d.dirs, so two
  // modules leave two directories holding one agent apiece. The adapter's
  // memberIndex encodes spawnSequence as the flat member index across ALL
  // directories — agentCellOf must flatten the same way, or the second
  // module's agent is unreachable by any spawnSequence (the multi-module
  // metacircular gap).
  ExecutorHarness h;
  VagentExecutor exec;
  const auto imageA = h.lower("module moda\nevent GoA\nagent A {\n"
                              "  var mark: Int := 0\n"
                              "  on GoA { mark := 1 }\n"
                              "}\n");
  ASSERT_TRUE(imageA);
  const auto imageB = h.lower("module modb\nevent GoB\nagent B {\n"
                              "  var mark: Int := 0\n"
                              "  on GoB { mark := 2 }\n"
                              "}\n");
  ASSERT_TRUE(imageB);
  ASSERT_EQ(imageA->agents.size(), 1u);
  ASSERT_EQ(imageB->agents.size(), 1u);
  ASSERT_NE(imageA->agentCell, imageB->agentCell);
  // Flat member order is [A, B] — B is spawnSequence 2. A turn delivering
  // GoB must run on B's agent, leaving A untouched.
  ASSERT_TRUE(exec(h.execution("GoB", 2), h.ctx));
  EXPECT_EQ(h.varInt(imageB->agents[0], "mark"), 2);
  EXPECT_EQ(h.varInt(imageA->agents[0], "mark"), 0);
}

TEST(VagentExecutorTest, SameModuleTwoAgentsIsolateOnClauses) {
  // Two agents in ONE module both write `on Tick`: they share the module's
  // single Tick symbol, so without per-clause +d.holder ownership both
  // handlers ran on either agent's turn — each clause's body bound to its
  // own declaring agent's var holders, so A's turn also fired B's clause
  // and vice versa. mintClause now stamps each clause's owning agent and
  // dispatchEvent runs only the receiver's own.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module moda\nevent Tick\n"
                             "agent A {\n"
                             "  var mark: Int := 0\n"
                             "  on Tick { mark := 1 }\n"
                             "}\n"
                             "agent B {\n"
                             "  var mark: Int := 0\n"
                             "  on Tick { mark := 2 }\n"
                             "}\n");
  ASSERT_TRUE(image);
  ASSERT_EQ(image->agents.size(), 2u);
  // Flat order [A, B]: A is spawnSequence 1, B is 2. A's turn runs only
  // A's clause — B's mark must stay 0 (previously B's clause cross-fired
  // and wrote B's holder from A's turn).
  ASSERT_TRUE(exec(h.execution("Tick", 1), h.ctx));
  EXPECT_EQ(h.varInt(image->agents[0], "mark"), 1);
  EXPECT_EQ(h.varInt(image->agents[1], "mark"), 0);
  ASSERT_TRUE(exec(h.execution("Tick", 2), h.ctx));
  EXPECT_EQ(h.varInt(image->agents[0], "mark"), 1);
  EXPECT_EQ(h.varInt(image->agents[1], "mark"), 2);
}

TEST(VagentExecutorTest, SameModuleTwoAgentsIsolateGoalClauses) {
  // The goal-side twin of SameModuleTwoAgentsIsolateOnClauses: two
  // agents in ONE module plan for the same goal, sharing the module's
  // single Work symbol. Each turn's adopt resolves the same symbol, so
  // without the selectClause owner filter B's adoption picked A's
  // rank-earlier clause and ran A's plan body — B's mark never moved.
  // Selection now keeps only clauses whose +d.holder names the bound
  // agent (or its type), so each adopt runs its own declarer's plan.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto image = h.lower("module demo\nevent Tick\ngoal Work() perform\n"
                             "agent A {\n"
                             "  var mark: Int := 0\n"
                             "  on Tick { adopt Work() }\n"
                             "  plan pa for Work { mark := 1 }\n"
                             "}\n"
                             "agent B {\n"
                             "  var mark: Int := 0\n"
                             "  on Tick { adopt Work() }\n"
                             "  plan pb for Work { mark := 2 }\n"
                             "}\n");
  ASSERT_TRUE(image);
  ASSERT_EQ(image->agents.size(), 2u);
  // Flat order [A, B]: A is spawnSequence 1, B is 2. Each agent's turn
  // adopts Work on its own cell; settle runs the selected plan's body
  // against that agent's vars.
  ASSERT_TRUE(exec(h.execution("Tick", 1), h.ctx));
  EXPECT_EQ(h.varInt(image->agents[0], "mark"), 1);
  EXPECT_EQ(h.varInt(image->agents[1], "mark"), 0);
  ASSERT_TRUE(exec(h.execution("Tick", 2), h.ctx));
  EXPECT_EQ(h.varInt(image->agents[0], "mark"), 1);
  EXPECT_EQ(h.varInt(image->agents[1], "mark"), 2);
}

TEST(VagentExecutorTest, CrossModuleEmitReachesPeerOnClause) {
  // The in-language StageRequest shape across module directories: module
  // A's agent emits an event, the outbox routes it by name across BOTH
  // directories, and module B's agent runs its `on` clause on the
  // delivered percept. Both modules declare `event Relay` — same-named
  // event symbols are module-local, so dispatch must collect every match
  // and let each clause's +d.holder owner pick its agent, or B's handler
  // is unreachable behind A's first-match symbol.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto imageA = h.lower("module moda\nevent GoA\nevent Relay\n"
                              "agent A {\n"
                              "  on GoA { emit Relay{} }\n"
                              "}\n");
  ASSERT_TRUE(imageA);
  const auto imageB = h.lower("module modb\nevent Relay\nagent B {\n"
                              "  var mark: Int := 0\n"
                              "  on Relay { mark := 7 }\n"
                              "}\n");
  ASSERT_TRUE(imageB);

  // A's turn stages the emit on its outbox.
  ASSERT_TRUE(exec(h.execution("GoA", 1), h.ctx));
  const auto outbox =
      VagentExecutor::drainOutbox(h.ctx.arena, h.ctx.core, imageA->agents[0]);
  ASSERT_EQ(outbox.size(), 1u);
  EXPECT_EQ(outbox[0].kind, "emit");

  // Route resolves Relay's broadcast to every member across both
  // directories; deliver stages the percept on each, then B's turn runs
  // its on Relay clause.
  const auto deliveries = VagentExecutor::route(h.ctx.arena, h.ctx.core,
                                                h.ctx.core.home(), outbox[0]);
  ASSERT_FALSE(deliveries.empty());
  for (const auto &d : deliveries) exec.deliver(h.ctx.arena, h.ctx.core, d);
  ASSERT_TRUE(exec(h.execution("", 2), h.ctx));
  EXPECT_EQ(h.varInt(imageB->agents[0], "mark"), 7);
}

TEST(VagentExecutorTest, CrossModuleGoalAdoptionResolvesOwnModule) {
  // Both modules declare `goal Work()` — same-named goal symbols are
  // module-local, one per module's +d.vars. `adopt Work()` must resolve
  // the *executing agent's* module symbol: before per-module
  // binds.ownModule the bare-name lookup first-matched moda's Work for
  // BOTH agents, so modb's plan clause — filed on modb's Work host —
  // never selected and B's mark stayed 0. Each directory's +d.name
  // stamp now names its module, and moduleSymbolNamed searches the
  // bound agent's own module first.
  ExecutorHarness h;
  VagentExecutor exec;
  const auto imageA = h.lower("module moda\nevent Tick\ngoal Work() perform\n"
                              "agent A {\n"
                              "  var mark: Int := 0\n"
                              "  on Tick { adopt Work() }\n"
                              "  plan pa for Work { mark := 1 }\n"
                              "}\n");
  ASSERT_TRUE(imageA);
  const auto imageB = h.lower("module modb\nevent Tick\ngoal Work() perform\n"
                              "agent B {\n"
                              "  var mark: Int := 0\n"
                              "  on Tick { adopt Work() }\n"
                              "  plan pb for Work { mark := 2 }\n"
                              "}\n");
  ASSERT_TRUE(imageB);
  // Flat member order [A, B]: A is spawnSequence 1, B is 2.
  ASSERT_TRUE(exec(h.execution("Tick", 1), h.ctx));
  EXPECT_EQ(h.varInt(imageA->agents[0], "mark"), 1);
  EXPECT_EQ(h.varInt(imageB->agents[0], "mark"), 0);
  ASSERT_TRUE(exec(h.execution("Tick", 2), h.ctx));
  EXPECT_EQ(h.varInt(imageA->agents[0], "mark"), 1);
  EXPECT_EQ(h.varInt(imageB->agents[0], "mark"), 2);
}

TEST(VagentExecutorTest, StagedDriverLowersModulesIntoSharedArena) {
  StagedDriver driver;
  const auto lexerPath = driver.addModule([&] {
    std::ifstream input("apps/common/xanadu/vagent/stdlib/lexer.vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  }());
  ASSERT_TRUE(lexerPath) << "lexer: "
                         << (lexerPath ? "" : lexerPath.error().front().detail);
  EXPECT_EQ(*lexerPath, "std:compiler:lexer");
  const auto astPath = driver.addModule([&] {
    std::ifstream input("apps/common/xanadu/vagent/stdlib/ast.vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  }());
  ASSERT_TRUE(astPath);
  EXPECT_EQ(*astPath, "std:compiler:ast");
  ASSERT_EQ(driver.modules().size(), 2u);
  // Both modules share the one program root and register distinct modules
  // on its +d.stdlib rank.
  EXPECT_EQ(driver.modules()[0].image.programRoot,
            driver.modules()[1].image.programRoot);
  EXPECT_NE(driver.modules()[0].image.ownModule,
            driver.modules()[1].image.ownModule);
}

TEST(VagentExecutorTest, StagedDriverInvokesScalarDefsAcrossModules) {
  StagedDriver driver;
  for (const char *name : {"lexer", "ast"}) {
    const std::string path =
        "apps/common/xanadu/vagent/stdlib/" + std::string{name} + ".vagent";
    std::ifstream input(path);
    ASSERT_TRUE(input.is_open()) << path;
    std::stringstream buffer;
    buffer << input.rdbuf();
    ASSERT_TRUE(driver.addModule(buffer.str()));
  }

  const auto keyword = driver.invoke("std:compiler:lexer", "is_keyword",
                                     {CellValue(std::string{"achieve"})});
  ASSERT_EQ(keyword.refusal, StageInvoke::Refusal::None) << keyword.detail;
  ASSERT_TRUE(keyword.result.has_value());
  EXPECT_EQ(*keyword.result, CellValue(true));

  const auto notKeyword = driver.invoke("std:compiler:lexer", "is_keyword",
                                        {CellValue(std::string{"zzz"})});
  ASSERT_EQ(notKeyword.refusal, StageInvoke::Refusal::None);
  EXPECT_EQ(*notKeyword.result, CellValue(false));

  // A pure classifier in the sibling module resolves and runs through the
  // same shared-arena dispatch — the cross-module half Pattern A needs.
  const auto isExpr = driver.invoke("std:compiler:ast", "is_expr",
                                    {CellValue(std::string{"lit.int"})});
  ASSERT_EQ(isExpr.refusal, StageInvoke::Refusal::None) << isExpr.detail;
  EXPECT_EQ(*isExpr.result, CellValue(true));

  // A var-reading scanner def: DIGITS/IDENT_PART_CHARS are literal-initialized
  // `var`s baked at lowering, so no turn is needed to see them.
  const auto tokenKind =
      driver.invoke("std:compiler:lexer", "next_token_kind",
                    {CellValue(std::string{"42 + x"}),
                     CellValue(std::int64_t{0}), CellValue(std::int64_t{6})});
  ASSERT_EQ(tokenKind.refusal, StageInvoke::Refusal::None) << tokenKind.detail;
  EXPECT_EQ(*tokenKind.result, CellValue(std::string{"Integer"}));
}

TEST(VagentExecutorTest, StagedDriverReportsDispatchRefusals) {
  StagedDriver driver;
  for (const char *name : {"ast", "fragment"}) {
    const std::string path =
        "apps/common/xanadu/vagent/stdlib/" + std::string{name} + ".vagent";
    std::ifstream input(path);
    ASSERT_TRUE(input.is_open()) << path;
    std::stringstream buffer;
    buffer << input.rdbuf();
    ASSERT_TRUE(driver.addModule(buffer.str()));
  }

  // An unregistered module path.
  EXPECT_EQ(driver.invoke("std:compiler:missing", "is_expr", {}).refusal,
            StageInvoke::Refusal::ModuleNotFound);
  // A real module, a def it doesn't declare.
  EXPECT_EQ(driver.invoke("std:compiler:ast", "no_such_def", {}).refusal,
            StageInvoke::Refusal::SymbolNotFound);
  // A spine-bodied def reports its class rather than a VM fault —
  // build_and_register carries build_fragment/validate/register host
  // verbs, so its symbol lowers to a +d.step root runFragment can't run.
  const auto spine =
      driver.invoke("std:compiler:fragment", "build_and_register", {});
  EXPECT_EQ(spine.refusal, StageInvoke::Refusal::SpineBody) << spine.detail;
}

TEST(VagentExecutorTest, StagedDriverLexAllComposesLexerStage) {
  StagedDriver driver;
  const std::string path = "apps/common/xanadu/vagent/stdlib/lexer.vagent";
  std::ifstream input(path);
  ASSERT_TRUE(input.is_open()) << path;
  std::stringstream buffer;
  buffer << input.rdbuf();
  ASSERT_TRUE(driver.addModule(buffer.str()));

  // Pattern A's first concrete stage: the driver loops the lexer's scalar
  // helpers into a real token stream — proof the pass helpers compose into
  // compiler work, not just isolated predicates.
  const auto tokens = driver.lexAll("let x := 42");
  ASSERT_TRUE(tokens) << tokens.error().detail;
  ASSERT_EQ(tokens->size(), 4u);
  EXPECT_EQ(tokens->at(0).kind, "Keyword");
  EXPECT_EQ(tokens->at(0).text, "let");
  EXPECT_EQ(tokens->at(1).kind, "Identifier");
  EXPECT_EQ(tokens->at(1).text, "x");
  EXPECT_EQ(tokens->at(2).kind, "Assign");
  EXPECT_EQ(tokens->at(2).text, ":=");
  EXPECT_EQ(tokens->at(3).kind, "Integer");
  EXPECT_EQ(tokens->at(3).text, "42");

  // Whitespace and a `#` comment are trivia the skip helper consumes —
  // they produce no tokens. The `\n` that ends the comment is itself a
  // real Newline token (`is_whitespace` covers only space/tab/CR).
  const auto commented = driver.lexAll("# note\nlet y := 7");
  ASSERT_TRUE(commented) << commented.error().detail;
  ASSERT_EQ(commented->size(), 5u);
  EXPECT_EQ(commented->at(0).kind, "Newline");
  EXPECT_EQ(commented->at(0).text, "\n");
  EXPECT_EQ(commented->at(1).text, "let");
  EXPECT_EQ(commented->at(4).text, "7");

  // Whitespace-only source lexes to no tokens (`\n` would be a Newline).
  const auto empty = driver.lexAll("   ");
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->empty());
  // A lone newline is one Newline token.
  const auto newline = driver.lexAll("\n");
  ASSERT_TRUE(newline);
  ASSERT_EQ(newline->size(), 1u);
  EXPECT_EQ(newline->at(0).kind, "Newline");
}

TEST(VagentExecutorTest, StagedDriverLexAllScalesPastSpillBudget) {
  StagedDriver driver;
  const std::string path = "apps/common/xanadu/vagent/stdlib/lexer.vagent";
  std::ifstream input(path);
  ASSERT_TRUE(input.is_open()) << path;
  std::stringstream buffer;
  buffer << input.rdbuf();
  ASSERT_TRUE(driver.addModule(buffer.str()));

  // Every member-call site spills the caller's working set, so the
  // recursive lex_from used to exhaust the per-fragment cycle budget at
  // about a dozen tokens; spilling only what the continuation reads keeps
  // the per-token cost small enough for real source.
  std::string source;
  for (int i = 0; i < 12; ++i) source += "let x := 42 ";
  const auto tokens = driver.lexAll(source);
  ASSERT_TRUE(tokens) << tokens.error().detail;
  EXPECT_EQ(tokens->size(), 48u);
}

TEST(VagentExecutorTest, StagedDriverRunsRecursiveComposedDefs) {
  // Stage entry-point defs will look like this: a `def` that calls sibling
  // member defs and recurses, staying scalar (+d.entry) so runFragment runs
  // it. This inline module proves the composition the pass modules will
  // need — sibling calls, tail recursion, and a param read after nested
  // calls (the §5.2 operand-temp hazard the executor spills around).
  StagedDriver driver;
  ASSERT_TRUE(driver.addModule(R"vagent(
module std:test:stage

agent Stage {
  def double(x: Int): Int { x * 2 }
  def sum_to(n: Int, acc: Int): Int {
    if n <= 0 then acc else sum_to(n - 1, acc + n)
  }
  def composed(n: Int): Int {
    double(n) + sum_to(n, 0)
  }
  def tricky(n: Int): Int {
    let d := double(n)
    let s := sum_to(n, 0)
    n + d + s
  }
}
)vagent"));

  // composed(5) = double(5) + sum_to(5,0) = 10 + 15 = 25.
  const auto composed =
      driver.invoke("std:test:stage", "composed", {CellValue{std::int64_t{5}}});
  ASSERT_EQ(composed.refusal, StageInvoke::Refusal::None) << composed.detail;
  ASSERT_TRUE(composed.result.has_value());
  EXPECT_EQ(*composed.result, CellValue(std::int64_t{25}));

  // tricky(5): reads param `n` after two nested member calls — the value
  // must be the caller's 5, not a clobbered frame's. = 5 + 10 + 15 = 30.
  const auto tricky =
      driver.invoke("std:test:stage", "tricky", {CellValue{std::int64_t{5}}});
  ASSERT_EQ(tricky.refusal, StageInvoke::Refusal::None) << tricky.detail;
  ASSERT_TRUE(tricky.result.has_value());
  EXPECT_EQ(*tricky.result, CellValue(std::int64_t{30}));
}

TEST(VagentExecutorTest, StagedDriverSurfacesStructuredResultCells) {
  // Stage products are arena manifolds, but a fragment's CellValue channel
  // carries both literal Ints and — for ref-typed results — the produced
  // cell's position as an int64. `resultIsRefTyped` reads the descriptor's
  // declared result type (the same channel member:call's refTypedResult
  // uses) to tell the two apart, and `resultCell` exposes the cell so a
  // structured product is inspectable rather than an ambiguous integer.
  StagedDriver driver;
  auto added = driver.addModule(R"vagent(
module std:test:transport

agent Transport {
  def as_int(x: Int): Int { x + 1 }
  def as_bool(x: Int): Bool {
    if x > 0 then true else false
  }
  def as_str(): Str { "hi" }
  def as_list(): List<Int> { [1, 2, 3] }
  def as_opt_int_none(): Opt<Int> { none }
  def as_opt_cell_none(): Opt<Cell> { none }
}
)vagent");
  ASSERT_TRUE(added) << (added ? "" : added.error().front().detail);

  auto &arena = driver.context().arena;

  // Scalar results stay literal: resultCell stays noCell and `result`
  // carries the value itself, not a position.
  const auto asInt = driver.invoke("std:test:transport", "as_int",
                                   {CellValue{std::int64_t{41}}});
  ASSERT_EQ(asInt.refusal, StageInvoke::Refusal::None) << asInt.detail;
  ASSERT_TRUE(asInt.result.has_value());
  EXPECT_EQ(*asInt.result, CellValue(std::int64_t{42}));
  EXPECT_EQ(asInt.resultCell, zigzag::noCell);

  const auto asBool = driver.invoke("std:test:transport", "as_bool",
                                    {CellValue{std::int64_t{1}}});
  ASSERT_EQ(asBool.refusal, StageInvoke::Refusal::None) << asBool.detail;
  ASSERT_TRUE(asBool.result.has_value());
  EXPECT_EQ(*asBool.result, CellValue(true));
  EXPECT_EQ(asBool.resultCell, zigzag::noCell);

  const auto asStr = driver.invoke("std:test:transport", "as_str", {});
  ASSERT_EQ(asStr.refusal, StageInvoke::Refusal::None) << asStr.detail;
  ASSERT_TRUE(asStr.result.has_value());
  EXPECT_EQ(*asStr.result, CellValue(std::string{"hi"}));
  EXPECT_EQ(asStr.resultCell, zigzag::noCell);

  // A ref-typed result: `result` carries a typed reference to the produced
  // cell and `resultCell` names the same cell — a real arena cell the
  // caller can walk, not an opaque integer.
  const auto asList = driver.invoke("std:test:transport", "as_list", {});
  ASSERT_EQ(asList.refusal, StageInvoke::Refusal::None) << asList.detail;
  ASSERT_TRUE(asList.result.has_value());
  const auto *listRef =
      std::get_if<zigzag::vortex::CellReference>(&*asList.result);
  ASSERT_NE(listRef, nullptr);
  EXPECT_NE(asList.resultCell, zigzag::noCell);
  EXPECT_EQ(asList.resultCell, listRef->cell);
  EXPECT_TRUE(arena.contains(asList.resultCell))
      << "structured result did not surface as a live arena cell";

  // `none` has two faces on the ref channel. `Opt<Int>` is scalar-classified
  // (Opt strips to Int), so its none stays off resultCell entirely. `Opt<Cell>`
  // is ref-typed and its none materializes as the canonical noneCell sentinel
  // — a real, stable cell position the same one #OPT_IS_SOME compares — so
  // resultCell surfaces it faithfully rather than collapsing to noCell.
  const auto optIntNone =
      driver.invoke("std:test:transport", "as_opt_int_none", {});
  ASSERT_EQ(optIntNone.refusal, StageInvoke::Refusal::None)
      << optIntNone.detail;
  EXPECT_EQ(optIntNone.resultCell, zigzag::noCell);

  const auto optCellNone =
      driver.invoke("std:test:transport", "as_opt_cell_none", {});
  ASSERT_EQ(optCellNone.refusal, StageInvoke::Refusal::None)
      << optCellNone.detail;
  EXPECT_EQ(optCellNone.resultCell, driver.context().core.noneCell());
  EXPECT_TRUE(arena.contains(optCellNone.resultCell));
}

TEST(VagentExecutorTest, StagedDriverReadsSequenceElements) {
  // resultCell names the product head; sequenceElements walks the
  // materialize() layout — head +d.grab→first, then each element's +d.step
  // →next — so a List/Tuple literal's contents are actually readable, not
  // just a valid cell reference.
  StagedDriver driver;
  ASSERT_TRUE(driver.addModule(R"vagent(
module std:test:sequences

agent Sequences {
  def numbers(): List<Int> { [1, 2, 3] }
  def pair(): Tuple<Int, Int> { (4, 5) }
  def empty(): List<Int> { [] }
  def nested(): List<List<Int>> { [[7], [8, 9]] }
}
)vagent"));
  auto &arena       = driver.context().arena;
  const auto intsOf = [&](zigzag::CellRef head) {
    std::vector<std::int64_t> out;
    for (const CellRef e : driver.sequenceElements(head))
      out.push_back(arena.asInt64(e).value_or(-1));
    return out;
  };

  const auto numbers = driver.invoke("std:test:sequences", "numbers", {});
  ASSERT_EQ(numbers.refusal, StageInvoke::Refusal::None) << numbers.detail;
  EXPECT_EQ(intsOf(numbers.resultCell), (std::vector<std::int64_t>{1, 2, 3}));

  // A Tuple shares the same materialize layout.
  const auto pair = driver.invoke("std:test:sequences", "pair", {});
  ASSERT_EQ(pair.refusal, StageInvoke::Refusal::None) << pair.detail;
  EXPECT_EQ(intsOf(pair.resultCell), (std::vector<std::int64_t>{4, 5}));

  // `[]` is the canonical emptyListCell — no grab, so no elements.
  const auto empty = driver.invoke("std:test:sequences", "empty", {});
  ASSERT_EQ(empty.refusal, StageInvoke::Refusal::None) << empty.detail;
  EXPECT_TRUE(driver.sequenceElements(empty.resultCell).empty());

  // A nested element is itself a head: its cell holds the inner list's
  // position as an int64, which sequenceElements reads once resolved to
  // a CellRef — the same scalar/ref ambiguity resultCell disambiguates
  // at the top level, now one rank down.
  const auto nested = driver.invoke("std:test:sequences", "nested", {});
  ASSERT_EQ(nested.refusal, StageInvoke::Refusal::None) << nested.detail;
  const auto outer = driver.sequenceElements(nested.resultCell);
  ASSERT_EQ(outer.size(), 2u);
  const auto innerHead = [&](std::size_t i) {
    return namedCell(arena, outer.at(i)).value_or(zigzag::noCell);
  };
  EXPECT_EQ(intsOf(innerHead(0)), (std::vector<std::int64_t>{7}));
  EXPECT_EQ(intsOf(innerHead(1)), (std::vector<std::int64_t>{8, 9}));
}

TEST(VagentExecutorTest, StagedDriverReadsHostOpSequences) {
  // The other rank shape: host operations mint chain lists whose head IS
  // element[0] — head -step→ e1… with no container and no +d.grab — where
  // materialize() literals hang a container off +d.grab instead.
  // sequenceElements normalizes both, matching VortexStdLib::rankElements.
  StagedDriver driver;
  ASSERT_TRUE(driver.addModule(R"vagent(
module std:test:hostseq

agent HostSeq {
  def rng(): List<Int> { 1..4 }
  def mapkeys(): List<Str> {
    let m: Map<Str, Int> := Map { "a": 1, "b": 2 }
    m.keys()
  }
}
)vagent"));
  auto &arena = driver.context().arena;

  const auto rng = driver.invoke("std:test:hostseq", "rng", {});
  ASSERT_EQ(rng.refusal, StageInvoke::Refusal::None) << rng.detail;
  ASSERT_NE(rng.resultCell, zigzag::noCell);
  EXPECT_TRUE(arena.contains(rng.resultCell));
  std::vector<std::int64_t> values;
  for (const CellRef e : driver.sequenceElements(rng.resultCell))
    values.push_back(arena.asInt64(e).value_or(-1));
  EXPECT_EQ(values, (std::vector<std::int64_t>{1, 2, 3, 4}));

  const auto keys = driver.invoke("std:test:hostseq", "mapkeys", {});
  ASSERT_EQ(keys.refusal, StageInvoke::Refusal::None) << keys.detail;
  ASSERT_NE(keys.resultCell, zigzag::noCell);
  std::vector<std::string> names;
  for (const CellRef e : driver.sequenceElements(keys.resultCell))
    names.push_back(arena.textOf(e));
  EXPECT_EQ(names, (std::vector<std::string>{"a", "b"}));
}

TEST(VagentExecutorTest, StagedDriverReadsMapEntries) {
  // A Map product is the std:map AVL: mapRoot's +d.step rank holds the
  // key nodes in sorted order, each node renders as its key and hangs
  // the value off +d.values. mapEntries reads that layout the way
  // sequenceElements reads lists — key and value stay cells so a
  // ref-typed payload keeps its head identity one rank down.
  StagedDriver driver;
  ASSERT_TRUE(driver.addModule(R"vagent(
module std:test:maps

agent Maps {
  def scores(): Map<Str, Int> { Map { "alpha": 1, "beta": 2, "gamma": 3 } }
  def empty(): Map<Str, Int> { Map {} }
}
)vagent"));
  auto &core       = driver.context().core;
  const auto strOf = [&](zigzag::CellRef c) {
    const auto v  = core.render(c);
    const auto *s = v ? std::get_if<std::string>(&*v) : nullptr;
    return s ? *s : std::string{};
  };
  const auto intOf = [&](zigzag::CellRef c) {
    const auto v  = core.render(c);
    const auto *i = v ? std::get_if<std::int64_t>(&*v) : nullptr;
    return i ? *i : std::int64_t{-1};
  };

  const auto scores = driver.invoke("std:test:maps", "scores", {});
  ASSERT_EQ(scores.refusal, StageInvoke::Refusal::None) << scores.detail;
  ASSERT_NE(scores.resultCell, zigzag::noCell);
  const auto entries = driver.mapEntries(scores.resultCell);
  ASSERT_EQ(entries.size(), 3u);
  // Sorted by key — the AVL's in-order step rank, matching mapKeys.
  EXPECT_EQ(strOf(entries[0].key), "alpha");
  EXPECT_EQ(intOf(entries[0].value), 1);
  EXPECT_EQ(strOf(entries[1].key), "beta");
  EXPECT_EQ(intOf(entries[1].value), 2);
  EXPECT_EQ(strOf(entries[2].key), "gamma");
  EXPECT_EQ(intOf(entries[2].value), 3);

  // `Map {}` is a bare createMap cell — no step rank, so no entries.
  const auto empty = driver.invoke("std:test:maps", "empty", {});
  ASSERT_EQ(empty.refusal, StageInvoke::Refusal::None) << empty.detail;
  EXPECT_TRUE(driver.mapEntries(empty.resultCell).empty());
}

TEST(VagentExecutorTest, StdlibPassModulesLowerToImages) {
  // The metacircular passes are `agent` def-libraries the orchestrator
  // will dispatch StageRequests to. Before any cross-module invocation
  // can work each module must at least *lower* to a spawnable image —
  // the cognitive suite only parses them to R1. This is the baseline
  // gate: a module that fails to lower can't be a pass agent.
  //
  // Baseline: all fourteen modules lower cleanly to spawnable images.
  // Two former blockers landed:
  //   * fragment's `let x := <meta-call>` bound the agent-var result at
  //     run time yet registered no compile-time binding — fixed by
  //     metaVerbResultType minting a state-side spineBindings slot.
  //   * coordinator declares two `agent`s; multi-agent image assembly
  //     landed — each `agent` decl mints its own member cell on the
  //     shared directory and files its member walk under currentAgent_,
  //     with image.agentCell staying the first (primary) agent.
  // Lowering is the gate here, not execution fidelity: coordinator's
  // worker→coordinator report channels (tell/emit payload marshal) and
  // per-instance clause ownership (+d.holder is minted but unread) are
  // documented residuals that don't block a module producing an image.
  // If a module regresses out of this set the failure names it — keep
  // knownIncomplete honest rather than deleting the assertion.
  ExecutorHarness h;
  const std::vector<std::string> modules = {
      "ast",         "lexer",    "parser",      "expand",    "resolve",
      "checker",     "emitter",  "fragment",    "decls",     "mind",
      "arbitration", "compiler", "coordinator", "exprparse",
  };
  const std::vector<std::string> knownIncomplete = {};
  std::vector<std::string> failed;
  for (const auto &name : modules) {
    const std::string path =
        "apps/common/xanadu/vagent/stdlib/" + name + ".vagent";
    std::ifstream input(path);
    ASSERT_TRUE(input.is_open()) << path;
    std::stringstream buffer;
    buffer << input.rdbuf();
    auto image = h.lower(buffer.str());
    if (!image) {
      failed.push_back(name);
      for (const auto &d : image.error())
        fprintf(stderr, "lower %s: %s\n", name.c_str(), d.detail.c_str());
    }
  }
  std::sort(failed.begin(), failed.end());
  EXPECT_EQ(failed, knownIncomplete)
      << "stdlib lowering baseline changed — a module newly failing is a "
         "regression; one newly passing means Stage 2-4 landed, so move "
         "it out of knownIncomplete";
}

} // namespace

TEST(VagentExecutorTest, StagedDriverParsesRealModuleThroughStages) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "parser"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;

  // lex -> serialize -> parse over a whole stdlib module: before the
  // liveness-pruned spill, the parser's per-line recursion exhausted the
  // fragment cycle budget within a few dozen tokens. The lexer serializes a
  // Newline as a bare record, so the host does the same.
  // A whole module still exceeds one fragment's cycle budget, so the
  // chunking of parse work across turns is the next step; a leading slice
  // of the real source covers the module/import/decl shapes.
  const auto source = read("ast");
  std::size_t cut   = 0;
  for (int lines = 0; lines < 15 && cut != std::string::npos; ++lines)
    cut = source.find('\n', cut == 0 ? 0 : cut + 1);
  const auto tokens = driver.lexAll(source.substr(0, cut));
  ASSERT_TRUE(tokens) << tokens.error().detail;
  std::string stream;
  for (const auto &token : *tokens)
    stream += token.kind + "\t" +
              (token.kind == "Newline" ? std::string{} : token.text) + "\n";
  const auto parsed =
      driver.invoke("std:compiler:parser", "parse_stream",
                    {CellValue(stream), CellValue(std::int64_t{0}),
                     CellValue(static_cast<std::int64_t>(stream.size())),
                     CellValue(std::string{}), CellValue(std::int64_t{0})});
  ASSERT_EQ(parsed.refusal, StageInvoke::Refusal::None) << parsed.detail;
  ASSERT_TRUE(parsed.result.has_value());
  EXPECT_FALSE(std::get<std::string>(*parsed.result).empty());
}

TEST(VagentExecutorTest, StagedDriverParseAllChunksMatchWholeRun) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "parser"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;

  const auto source = read("ast");
  const auto tokens = driver.lexAll(source);
  ASSERT_TRUE(tokens) << tokens.error().detail;

  // Chunk size must not change the product, and the whole module — which
  // overflows one fragment's budget — parses once it is chunked.
  const auto small = driver.parseAll(*tokens, 12);
  ASSERT_TRUE(small) << small.error().detail;
  const auto large = driver.parseAll(*tokens, 40);
  ASSERT_TRUE(large) << large.error().detail;
  EXPECT_FALSE(small->empty());
  EXPECT_EQ(*small, *large);

  // A prefix small enough for one fragment run is the unchunked oracle.
  const std::span<const LexToken> prefix{tokens->data(), 60};
  const auto whole   = driver.parseAll(prefix, 1000);
  const auto chunked = driver.parseAll(prefix, 4);
  ASSERT_TRUE(whole) << whole.error().detail;
  ASSERT_TRUE(chunked) << chunked.error().detail;
  EXPECT_EQ(*whole, *chunked);
}

TEST(VagentExecutorTest, StagedDriverExpandResolveChunkedMatchWholeRun) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "parser", "expand", "resolve"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;

  const auto tokens = driver.lexAll(read("ast"));
  ASSERT_TRUE(tokens) << tokens.error().detail;
  const auto parsed = driver.parseAll(*tokens);
  ASSERT_TRUE(parsed) << parsed.error().detail;

  const auto expanded = driver.expandAll(*parsed, 12);
  ASSERT_TRUE(expanded) << expanded.error().detail;
  const auto resolved = driver.resolveAll(*expanded, 12);
  ASSERT_TRUE(resolved) << resolved.error().detail;
  EXPECT_FALSE(resolved->empty());

  // Chunk size must not change either product.
  const auto expandedLarge = driver.expandAll(*parsed, 40);
  ASSERT_TRUE(expandedLarge) << expandedLarge.error().detail;
  EXPECT_EQ(*expanded, *expandedLarge);
  const auto resolvedLarge = driver.resolveAll(*expanded, 40);
  ASSERT_TRUE(resolvedLarge) << resolvedLarge.error().detail;
  EXPECT_EQ(*resolved, *resolvedLarge);
}

TEST(VagentExecutorTest, StagedDriverCheckAllChunkedCarriesDepth) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "parser", "expand", "resolve", "checker"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;

  const auto tokens = driver.lexAll(read("ast"));
  ASSERT_TRUE(tokens) << tokens.error().detail;
  const auto parsed = driver.parseAll(*tokens);
  ASSERT_TRUE(parsed) << parsed.error().detail;
  const auto expanded = driver.expandAll(*parsed);
  ASSERT_TRUE(expanded) << expanded.error().detail;
  const auto resolved = driver.resolveAll(*expanded);
  ASSERT_TRUE(resolved) << resolved.error().detail;

  // A balanced module checks clean however it is cut; chunking must not
  // invent an unclosed-bracket finding at a chunk boundary.
  const auto small = driver.checkAll(*resolved, 12);
  ASSERT_TRUE(small) << small.error().detail;
  const auto large = driver.checkAll(*resolved, 40);
  ASSERT_TRUE(large) << large.error().detail;
  EXPECT_EQ(*small, *large);
  EXPECT_EQ(small->find("err\t"), std::string::npos);

  // A genuinely unclosed bracket still surfaces from the last chunk.
  const auto unclosed =
      driver.checkAll("tok\tOpenBrace\t{\ntok\tIdentifier\tx\n"
                      "tok\tIdentifier\ty\n",
                      1);
  ASSERT_TRUE(unclosed) << unclosed.error().detail;
  EXPECT_NE(unclosed->find("err\tunbalanced_depth\t1"), std::string::npos);
}

TEST(VagentExecutorTest, StagedDriverAstProductMatchesCppDeclSkeleton) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "parser"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;

  auto &ctx        = driver.context();
  const auto &dims = ctx.core.dims();
  // Preorder "depth kind name" over the program/import/decl.* nodes — the
  // part of the R1 schema both producers share (the C++ marshal also
  // hangs params and expression bodies off decls).
  const std::function<void(CellRef, int, std::vector<std::string> &)> walk =
      [&](CellRef node, int depth, std::vector<std::string> &out) {
        const auto kind = ctx.arena.textOf(node);
        const bool keep = kind.starts_with("decl.") || kind == "import";
        if (keep) {
          const auto name = ctx.arena.linked(node, dims.name, Posward);
          out.push_back(std::to_string(depth) + " " + kind + " " +
                        (name ? ctx.arena.textOf(*name) : std::string{}));
        }
        if (!keep && kind != "program") return;
        for (auto child = ctx.arena.linked(node, dims.grab, Posward); child;
             child      = ctx.arena.linked(*child, dims.step, Posward))
          walk(*child, keep ? depth + 1 : depth, out);
      };

  for (const char *module : {"ast", "expand", "resolve", "checker", "lexer",
                             "parser", "fragment", "decls"}) {
    SCOPED_TRACE(module);
    const std::string source = read(module);
    const auto cpp           = parseProgramToR1(ctx.arena, ctx.core, source);
    ASSERT_TRUE(cpp) << cpp.error();

    const auto tokens = driver.lexAll(source);
    ASSERT_TRUE(tokens) << tokens.error().detail << " refusal="
                        << static_cast<int>(tokens.error().refusal)
                        << " cells=" << ctx.arena.cellCount();
    const auto parsed = driver.parseAll(*tokens);
    ASSERT_TRUE(parsed) << parsed.error().detail << " refusal="
                        << static_cast<int>(parsed.error().refusal);
    const auto cells = driver.astProduct(*parsed);
    ASSERT_TRUE(cells) << cells.error();

    std::vector<std::string> want, got;
    walk(*cpp, 0, want);
    walk(*cells, 0, got);
    ASSERT_FALSE(got.empty());
    std::size_t at = 0;
    while (at < got.size() && at < want.size() && got[at] == want[at]) ++at;
    EXPECT_TRUE(got == want)
        << "first difference at " << at << ": got "
        << (at < got.size() ? got[at] : "<end>") << " / want "
        << (at < want.size() ? want[at] : "<end>");
  }
}

TEST(VagentExecutorTest, StagedDriverLexAllSkipsSlashCommentsAndEscapes) {
  StagedDriver driver;
  std::ifstream input("apps/common/xanadu/vagent/stdlib/lexer.vagent");
  ASSERT_TRUE(input.is_open());
  std::stringstream buffer;
  buffer << input.rdbuf();
  ASSERT_TRUE(driver.addModule(buffer.str()));

  // `//` is a line comment (its text must not lex as keywords), and an
  // escaped quote does not end a string literal.
  const auto tokens = driver.lexAll("// agent record\nlet s := \"a\\\"b\" x");
  ASSERT_TRUE(tokens) << tokens.error().detail;
  ASSERT_EQ(tokens->size(), 6u);
  EXPECT_EQ(tokens->at(0).kind, "Newline");
  EXPECT_EQ(tokens->at(1).text, "let");
  EXPECT_EQ(tokens->at(4).kind, "String");
  EXPECT_EQ(tokens->at(4).text, "\"a\\\"b\"");
  EXPECT_EQ(tokens->at(5).text, "x");
}

TEST(VagentExecutorTest, StagedDriverExprCellsMatchCppParser) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "exprparse"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;

  auto &ctx        = driver.context();
  const auto &dims = ctx.core.dims();
  // Preorder "depth kind name" over every expression node — the R1
  // schema marshalAstToR1 and exprCells share (kind tag on the node,
  // payload on +d.name even when empty, children on +d.grab/+d.step).
  const std::function<void(CellRef, int, std::vector<std::string> &)> walk =
      [&](CellRef node, int depth, std::vector<std::string> &out) {
        const auto name = ctx.arena.linked(node, dims.name, Posward);
        out.push_back(std::to_string(depth) + " " + ctx.arena.textOf(node) +
                      " " + (name ? ctx.arena.textOf(*name) : std::string{}));
        for (auto child = ctx.arena.linked(node, dims.grab, Posward); child;
             child      = ctx.arena.linked(*child, dims.step, Posward))
          walk(*child, depth + 1, out);
      };

  for (const char *source :
       {"1 + 2 * 3", "a - b - c", "f(a, b + 1).x",
        "if x > 3 then x + 10 else x * 2", "-x * y", "not a == b | c",
        "a := b := 3", "(1 + 2) * 3", "()", "true & none", "\"hi\" ++ s",
        "x ? y", "if a then b", "f()"}) {
    SCOPED_TRACE(source);
    const auto tokens = driver.lexAll(source);
    ASSERT_TRUE(tokens) << tokens.error().detail;
    const auto cells = driver.exprCells(*tokens);
    ASSERT_TRUE(cells) << cells.error();
    const auto cpp = parseSourceToR1(ctx.arena, ctx.core, source);
    ASSERT_TRUE(cpp) << cpp.error();

    std::vector<std::string> want, got;
    walk(*cpp, 0, want);
    walk(*cells, 0, got);
    ASSERT_FALSE(got.empty());
    std::size_t at = 0;
    while (at < got.size() && at < want.size() && got[at] == want[at]) ++at;
    EXPECT_TRUE(got == want)
        << "first difference at " << at << ": got "
        << (at < got.size() ? got[at] : "<end>") << " / want "
        << (at < want.size() ? want[at] : "<end>");
  }
}

TEST(VagentExecutorTest, StagedDriverExprCellsBlocksMatchCppParser) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "exprparse"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;

  auto &ctx        = driver.context();
  const auto &dims = ctx.core.dims();
  const std::function<void(CellRef, int, std::vector<std::string> &)> walk =
      [&](CellRef node, int depth, std::vector<std::string> &out) {
        const auto name = ctx.arena.linked(node, dims.name, Posward);
        out.push_back(std::to_string(depth) + " " + ctx.arena.textOf(node) +
                      " " + (name ? ctx.arena.textOf(*name) : std::string{}));
        for (auto child = ctx.arena.linked(node, dims.grab, Posward); child;
             child      = ctx.arena.linked(*child, dims.step, Posward))
          walk(*child, depth + 1, out);
      };

  for (const char *source :
       {"{ 1 }", "{ let a := 1\n a + 2 }", "{ let a := 1; let b := a * 2; b }",
        "if c then { x } else { y }", "{ a\n b\n c }", "f({ 1 + 2 }, 3)",
        "(1 +\n 2)", "{ let x: Int := 5\n x }", "{ }"}) {
    SCOPED_TRACE(source);
    const auto tokens = driver.lexAll(source);
    ASSERT_TRUE(tokens) << tokens.error().detail;
    const auto cells = driver.exprCells(*tokens);
    ASSERT_TRUE(cells) << cells.error();
    const auto cpp = parseSourceToR1(ctx.arena, ctx.core, source);
    ASSERT_TRUE(cpp) << cpp.error();

    std::vector<std::string> want, got;
    walk(*cpp, 0, want);
    walk(*cells, 0, got);
    ASSERT_FALSE(got.empty());
    std::size_t at = 0;
    while (at < got.size() && at < want.size() && got[at] == want[at]) ++at;
    EXPECT_TRUE(got == want)
        << "first difference at " << at << ": got "
        << (at < got.size() ? got[at] : "<end>") << " / want "
        << (at < want.size() ? want[at] : "<end>");
  }
}

TEST(VagentExecutorTest, StagedDriverExprCellsReportsErrorNodes) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "exprparse"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;

  // An error node deep in the tree (the call's argument list) is found
  // and its message reported, not swallowed.
  for (const char *source : {"f(1 + )", "(1 + 2", "if a b"}) {
    SCOPED_TRACE(source);
    const auto tokens = driver.lexAll(source);
    ASSERT_TRUE(tokens) << tokens.error().detail;
    const auto cells = driver.exprCells(*tokens);
    ASSERT_FALSE(cells);
    EXPECT_NE(cells.error().find("exprCells:"), std::string::npos);
  }
}

TEST(VagentExecutorTest, LetAnnotationPromotesBareValueToOpt) {
  // compatible() lifts T to Opt<T>; the Let arm used to refuse it at
  // lowering. Opt's runtime form is the payload, so the value survives
  // and `none` stays distinguishable.
  StagedDriver driver;
  ASSERT_TRUE(driver.addModule(R"vagent(
module std:test:letpromote

agent P {
  def some_val(): Int {
    let x: Opt<Int> := 3
    x ?? 0
  }
  def none_val(): Int {
    let y: Opt<Int> := none
    y ?? 9
  }
}
)vagent"));
  const auto some = driver.invoke("std:test:letpromote", "some_val", {});
  ASSERT_EQ(some.refusal, StageInvoke::Refusal::None) << some.detail;
  ASSERT_TRUE(some.result);
  EXPECT_EQ(std::get<std::int64_t>(*some.result), 3);
  const auto none = driver.invoke("std:test:letpromote", "none_val", {});
  ASSERT_EQ(none.refusal, StageInvoke::Refusal::None) << none.detail;
  ASSERT_TRUE(none.result);
  EXPECT_EQ(std::get<std::int64_t>(*none.result), 9);
}

TEST(VagentExecutorTest, ZigzagPromoteLowersAsOptMicroVersion) {
  // checker, compiler and materializer agree on promote(Cell, Opt<Int>) ->
  // Opt<MicroVersion>; a `none` budget must read as unbounded, and a
  // failed promote (no bound store here) is `none`, not a fault.
  StagedDriver driver;
  ASSERT_TRUE(driver.addModule(R"vagent(
module std:test:promoteopt

import std:zigzag as zz

agent P {
  def sealed(c: Cell): Str {
    let v: Opt<MicroVersion> := zz.promote(c, none)
    if v != none then "sealed" else "none"
  }
}
)vagent"));
  const auto cell = driver.context().arena.makeCell("x");
  const auto run  = driver.invoke("std:test:promoteopt", "sealed",
                                  {CellValue{static_cast<std::int64_t>(cell)}});
  ASSERT_EQ(run.refusal, StageInvoke::Refusal::None) << run.detail;
  ASSERT_TRUE(run.result);
  EXPECT_TRUE(std::holds_alternative<std::string>(*run.result));
}

TEST(VagentExecutorTest, MicroVersionComparisonsGateConditionsAndPatterns) {
  // A MicroVersion comparison yields a plain Bool through #HYPER_CMP, so a
  // condition must gate on it (`if @b1 < @a1` once took the then-branch),
  // and pattern tests compare the canonical bare form the #HYPER ops
  // produce rather than the '@' source sigil.
  StagedDriver driver;
  ASSERT_TRUE(driver.addModule(R"vagent(
module std:test:mvgate

import std:hypertime (lca)

agent M {
  def less(): Int {
    if @b1 < @a1 then 1 else 0
  }
  def greater(): Int {
    if @b1 > @a1 then 1 else 0
  }
  def loops(): Int {
    let n := 0
    while @b1 < @a1 do { n := n + 1 }
    n
  }
  def guarded(v: MicroVersion): Int {
    match 1 with {
      1 where v > @a1 => 1
      _ => 0
    }
  }
  def matched(v: MicroVersion): Int {
    match v with {
      @a1 => 1
      _ => 0
    }
  }
}
)vagent"));
  const auto value = [&](const char *def) {
    const auto run = driver.invoke("std:test:mvgate", def, {});
    EXPECT_EQ(run.refusal, StageInvoke::Refusal::None) << def << run.detail;
    return run.result ? std::get<std::int64_t>(*run.result) : -1;
  };
  EXPECT_EQ(value("less"), 0);
  EXPECT_EQ(value("greater"), 1);
  EXPECT_EQ(value("loops"), 0);
  // The #HYPER ops produce the bare str() form; a pattern must meet it.
  const auto hit = driver.invoke("std:test:mvgate", "matched",
                                 {CellValue{std::string{"a1"}}});
  ASSERT_EQ(hit.refusal, StageInvoke::Refusal::None) << hit.detail;
  EXPECT_EQ(std::get<std::int64_t>(*hit.result), 1);
  const auto miss = driver.invoke("std:test:mvgate", "matched",
                                  {CellValue{std::string{"b1"}}});
  ASSERT_EQ(miss.refusal, StageInvoke::Refusal::None) << miss.detail;
  EXPECT_EQ(std::get<std::int64_t>(*miss.result), 0);
  // Guards order versions through #HYPER_CMP, not by comparing strings.
  for (const auto &[text, want] :
       std::vector<std::pair<std::string, int>>{{"b1", 1}, {"a1", 0}}) {
    const auto run =
        driver.invoke("std:test:mvgate", "guarded", {CellValue{text}});
    ASSERT_EQ(run.refusal, StageInvoke::Refusal::None) << run.detail;
    EXPECT_EQ(std::get<std::int64_t>(*run.result), want) << text;
  }
}

TEST(VagentExecutorTest, StagedMaterializeComparisonIsAGoalCheck) {
  // A comparison yields its right operand or fails — never a Bool — the
  // same as compiler.cpp's comparison arm, so `if`/`while`/guards need no
  // Bool gate of their own.
  ExecutorHarness h;
  auto &arena     = h.ctx.arena;
  const auto host = h.lower("agent Host {}");
  ASSERT_TRUE(host);
  auto binds =
      mintMetaBindSet(arena, h.ctx.core, h.ctx.core.home(), host->agentCell);
  ASSERT_TRUE(binds) << binds.error();
  MetaRuntime meta(h.ctx.core, h.ctx.vm, *binds);

  const std::string image = "frag\t0\tdecl.fn\tf\t-\n"
                            "sig\tdef\tf\t0\t( x : Int ) : Int\t0\n"
                            "tok\tOpenBrace\t{\n"
                            "tok\tKeyword\treturn\n"
                            "tok\tIdentifier\tx\n"
                            "op\t0\t#GT\t>\n"
                            "tok\tInteger\t3\n"
                            "tok\tCloseBrace\t}\n"
                            "image\t1\n";
  const auto manifest     = parseStagedManifest(image);
  ASSERT_TRUE(manifest) << manifest.error();
  const auto result =
      materializeFragment(arena, h.ctx.core, h.ctx.vm, meta, *manifest, 0);
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_TRUE(result.head.has_value());
  std::ignore = meta.drainPendingRegisters();

  const auto holds = meta.runFragment(*result.head, {std::int64_t{5}});
  EXPECT_TRUE(holds.produced);
  ASSERT_TRUE(holds.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*holds.result), 3);
  const auto fails = meta.runFragment(*result.head, {std::int64_t{1}});
  EXPECT_FALSE(fails.produced);
}
