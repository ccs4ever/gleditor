// std:shape: shapes and paths as values that a program in any language makes,
// combines, tests and applies. Each test holds the library to VQL: a shape made
// here is the one VQL writes, an answer is the opcode's, and a refusal is the
// one the opcode gives.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::ElementsAre;
using testing::HasSubstr;
using testing::IsEmpty;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

CellValue num(const std::int64_t n) { return CellValue{n}; }
CellValue text(const std::string_view t) { return CellValue{std::string{t}}; }
CellValue refTo(const CellRef cell) {
  return CellValue{CellReference{.cell = cell}};
}

struct Library : test_support::AbiFixture {
  using AbiFixture::cellValue;
  using AbiFixture::toValue;
};

/// Items a, b, c, d hang off home on d.items; a, c and d are tagged red, b
/// blue, and only b's tag has a d.sub neighbour.
struct StdShapeTest : testing::Test {
  Library abi;
  zigzag::ArenaManifold &arena     = abi.arena;
  zigzag::vortex::VortexCore &core = abi.core;
  zigzag::vortex::VortexVM &vm     = abi.vm;
  VQLEngine engine{core};
  zigzag::vortex::VortexStdLib &stdlib = abi.stdlib;
  zigzag::DimRef items                 = engine.resolveDimension("d.items");
  zigzag::DimRef tag                   = engine.resolveDimension("d.tag");
  zigzag::DimRef sub                   = engine.resolveDimension("d.sub");
  CellRef a{arena.makeCell("a")};
  CellRef b{arena.makeCell("b")};
  CellRef c{arena.makeCell("c")};
  CellRef d{arena.makeCell("d")};
  ShapeLimits limits{};

  void SetUp() override {
    ASSERT_TRUE(arena.link(core.home(), items, DimVector::POS, a));
    ASSERT_TRUE(arena.link(a, items, DimVector::POS, b));
    ASSERT_TRUE(arena.link(b, items, DimVector::POS, c));
    ASSERT_TRUE(arena.link(c, items, DimVector::POS, d));
    for (const auto [owner, text] :
         {std::pair{a, "red"}, {b, "blue"}, {c, "red"}, {d, "red"}})
      ASSERT_TRUE(arena.link(owner, tag, DimVector::POS, arena.makeCell(text)));
    ASSERT_TRUE(arena.link(*arena.linked(b, tag, DimVector::POS), sub,
                           DimVector::POS, arena.makeCell("s")));
  }

  [[nodiscard]] ShapeDimensions shapeDims() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }

  CellRef handleOf(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_TRUE(result.has_value())
        << query << ": " << (result ? "" : result.error().message);
    if (!result || result->size() != 1) return zigzag::noCell;
    return result->front();
  }

  static std::int64_t number(const std::uint64_t cell) {
    return static_cast<std::int64_t>(cell);
  }

  /// The opcode itself, minted as the compiler emits it: the oracle.
  struct Direct {
    zigzag::vortex::ExecutionResult execution;
    std::optional<bool> holds;
    std::uint64_t cycles{};
  };
  Direct direct(const CellRef candidate, const CellRef handle,
                const std::size_t maxCycles = 1000) {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(OpcodeKind::ShapeHolds);
    core.bindInput(op, candidate);
    core.bindInput(op, handle);
    for (const auto operand : {number(limits.maxRules), number(limits.maxDepth),
                               number(limits.maxPathSteps)})
      core.bindInput(op, arena.makeScalarCell(operand));
    core.bindOutput(op, out);
    const auto before = vm.totalCycles();
    Direct answer{.execution = vm.run(vm.spawnCursor(op), maxCycles),
                  .holds     = {}};
    answer.cycles = vm.totalCycles() - before;
    if (answer.execution.success)
      if (const auto value = core.render(out))
        if (const auto *flag = std::get_if<bool>(&*value)) answer.holds = *flag;
    return answer;
  }

  /// What a routine answers: a value, or each item of a list.
  std::expected<std::vector<CellRef>, std::string>
  answers(const std::string_view name, const std::vector<CellValue> &args) {
    namespace module = zigzag::vortex::abi;
    auto callee      = abi.callable("std:shape", name);
    if (!callee) return std::unexpected(callee.error().message);
    auto scope = abi.context->beginScope({});
    if (!scope) return std::unexpected(scope.error().message);
    std::vector<std::string> texts;
    texts.reserve(args.size());
    std::vector<module::Value> values;
    for (const auto &arg : args)
      values.push_back(abi.toValue(arg, texts).value());
    const auto done = abi.context->invoke(*scope, {.callee       = *callee,
                                                   .positional   = values,
                                                   .named        = {},
                                                   .budget       = {},
                                                   .cancellation = {}});
    std::vector<CellRef> found;
    std::expected<std::vector<CellRef>, std::string> result;
    const auto keep = [&](const auto &owned) {
      const auto value = abi.cellValue(owned);
      if (const auto *ref = std::get_if<CellReference>(&value))
        found.push_back(ref->cell);
    };
    if (const auto *failed = std::get_if<module::Failed>(&done.outcome)) {
      result = std::unexpected(failed->fault.message);
    } else if (const auto *one = std::get_if<module::Returned>(&done.outcome)) {
      for (const auto &value : one->values) keep(value);
    } else if (const auto *each = std::get_if<module::Yielded>(&done.outcome)) {
      while (true) {
        const auto pulled = abi.context->pull(each->stream, {});
        const auto *item  = std::get_if<module::Item>(&pulled.outcome);
        if (const auto *failed = std::get_if<module::Failed>(&pulled.outcome))
          result = std::unexpected(failed->fault.message);
        if (item == nullptr) break;
        for (const auto &value : item->values) keep(value);
      }
      std::ignore = abi.context->close(each->stream, module::CloseMode::Commit);
    }
    std::ignore = scope->end(module::ScopeEnd::Commit);
    if (result) result = std::move(found);
    return result;
  }
  std::vector<CellRef> cells(const std::string_view name,
                             const std::vector<CellValue> &args) {
    const auto found = answers(name, args);
    if (!found) ADD_FAILURE() << name << ": " << found.error();
    return found.value_or(std::vector<CellRef>{});
  }
  /// The one shape, path or cell a routine answers.
  CellValue made(const std::string_view name,
                 const std::vector<CellValue> &args) {
    const auto found = cells(name, args);
    EXPECT_EQ(found.size(), 1U) << name;
    return refTo(found.empty() ? zigzag::noCell : found.front());
  }
  std::string refusal(const std::string_view name,
                      const std::vector<CellValue> &args) {
    const auto found = answers(name, args);
    return found ? "it returned" : found.error();
  }
  std::optional<bool> holds(const CellRef cell, const CellValue &shape) {
    const auto found = cells("holds", {refTo(cell), shape});
    if (found.size() != 1) return std::nullopt;
    const auto value = core.render(found.front());
    const auto *flag = value ? std::get_if<bool>(&*value) : nullptr;
    return flag == nullptr ? std::nullopt : std::optional{*flag};
  }
  std::vector<CellRef> first(const CellRef anchor, const CellValue &shape) {
    return cells("first", {refTo(anchor), shape, text("d.items")});
  }

  /// What the rule rank of @p handle says, for a comparison of two shapes made
  /// by different makers.
  std::vector<std::string> rulesOf(const CellRef handle) {
    std::vector<std::string> out;
    const auto dims = shapeDims();
    const auto part = [&](const CellRef rule, const zigzag::DimRef along) {
      const auto cell = arena.linked(rule, along, DimVector::POS);
      return cell ? arena.textOf(*cell) : std::string{"-"};
    };
    for (const CellRef rule : zigzag::rankAfter(arena, handle, dims.rule)) {
      std::string line = arena.textOf(rule);
      for (const auto along :
           {dims.kind, dims.neg, dims.bidir, dims.dir, dims.target})
        line += " " + part(rule, along);
      if (arena.linked(rule, dims.dim, DimVector::POS))
        line += readDimensionEdge(arena, dims.dim, rule, "a rule") ? " edge"
                                                                   : " broken";
      if (const auto inner = nestedShapeOf(arena, dims, rule)) {
        line += " {";
        for (const auto &nested : rulesOf(inner->shape)) line += nested + ";";
        line += "}";
      }
      if (const auto via = arena.linked(rule, dims.via, DimVector::POS))
        line += " via " + stepsOf(*via);
      out.push_back(line);
    }
    return out;
  }
  std::string stepsOf(const CellRef path) {
    const auto dims  = findPathDimensions(core);
    const auto steps = readPath(arena, *dims, path, 64);
    if (!steps) return steps.error().message;
    std::string out;
    for (const auto &step : *steps) {
      out += "/";
      out += step.bidirectional                 ? "~"
             : step.direction == DimVector::POS ? "+"
                                                : "-";
      out += step.dimension;
      if (step.clamp) {
        out += "[" + std::to_string(step.clamp->start);
        if (step.clamp->end) out += "," + std::to_string(*step.clamp->end);
        out += "]";
      }
    }
    return out;
  }
  static CellRef cellOf(const CellValue &value) {
    return std::get<CellReference>(value).cell;
  }
};

constexpr const char *corpus[] = {
    "let $s := { +d.tag } return $s",
    "let $s := { +d.tag: \"red\" } return $s",
    "let $s := { !d.sub } return $s",
    "let $s := { +d.tag: { +d.sub } } return $s",
    "let $s := { +d.tag: { !d.sub } } return $s",
    "let $in := { +d.sub }; let $s := { +d.tag: $in } return $s",
    "let $s := { !*, +d.tag, ~d.items, +d.items } return $s",
};

// -- the shapes the library makes are VQL's -----------------------------------

TEST_F(StdShapeTest, EachMakerWritesTheRuleVqlWrites) {
  const auto same = [&](const CellValue &here, const std::string &there) {
    SCOPED_TRACE(there);
    EXPECT_EQ(
        rulesOf(cellOf(here)),
        rulesOf(handleOf("let $in := { +d.sub }; let $p := /+d.items/-d.tag; "
                         "let $s := " +
                         there + " return $s")));
  };
  const auto dimension = refTo(items);
  same(made("has", {text("d.tag")}), "{ +d.tag }");
  same(made("has", {text("+d.tag")}), "{ +d.tag }");
  same(made("has", {dimension}), "{ +d.items }");
  same(made("has", {text("-d.items")}), "{ -d.items }");
  same(made("has", {text("~d.tag")}), "{ ~d.tag }");
  same(made("lacks", {text("d.sub")}), "{ !d.sub }");
  same(made("has_value", {text("d.tag"), text("red")}), "{ +d.tag: \"red\" }");
  same(made("has_value", {text("-d.tag"), num(4)}), "{ -d.tag: 4 }");
  same(made("has_value", {text("d.tag"), CellValue{2.5}}), "{ +d.tag: 2.5 }");
  same(made("has_value", {text("d.tag"), made("has", {text("d.sub")})}),
       "{ +d.tag: $in }");
  same(made("has_value",
            {text("d.tag"), made("join", {made("step", {text("d.items")}),
                                          made("step", {text("-d.tag")})})}),
       "{ +d.tag: $p }");
  same(made("fallback", {text("d.tag"), text("green")}),
       "{ +d.tag ?: \"green\" }");
  same(made("open", {made("has", {text("d.tag")})}), "{ *, +d.tag }");
  same(made("combine", {made("exact", {made("has", {text("d.tag")})}),
                        made("lacks", {text("d.sub")})}),
       "{ !*, +d.tag, !d.sub }");
}

TEST_F(StdShapeTest, OpenAndExactReplaceTheWildcardOfTheShapeTheyAreGiven) {
  const auto tagged = made(
      "combine", {made("has", {text("d.tag")}), made("lacks", {text("d.sub")})});
  const auto exactOfOpen = made("exact", {made("open", {tagged})});
  const auto openOfExact = made("open", {made("exact", {tagged})});
  const auto written     = [&](const std::string &shape) {
    return rulesOf(handleOf("let $s := " + shape + " return $s"));
  };
  EXPECT_EQ(rulesOf(cellOf(exactOfOpen)), written("{ !*, +d.tag, !d.sub }"));
  EXPECT_EQ(rulesOf(cellOf(openOfExact)), written("{ *, +d.tag, !d.sub }"));
  // a has links on d.items besides its tag; lone has only its tag.
  const CellRef lone = arena.makeCell("lone");
  ASSERT_TRUE(arena.link(lone, tag, DimVector::POS, arena.makeCell("red")));
  EXPECT_EQ(holds(a, exactOfOpen), false);
  EXPECT_EQ(holds(lone, exactOfOpen), true);
  EXPECT_EQ(holds(a, openOfExact), true);
  EXPECT_EQ(holds(lone, openOfExact), true);
}


TEST_F(StdShapeTest, CombiningLeavesEachShapeAsItWas) {
  const auto inner  = made("has", {text("d.sub")});
  const auto tagged = made("has_value", {text("d.tag"), inner});
  const auto along  = made(
      "has_value", {text("d.items"),
                     made("step_between", {text("d.items"), num(1), num(1)})});
  const auto before = rulesOf(cellOf(tagged));
  const auto path   = rulesOf(cellOf(along));
  const auto both   = made("combine", {tagged, along});
  const auto twice  = made("combine", {both, tagged});
  EXPECT_EQ(rulesOf(cellOf(tagged)), before);
  EXPECT_EQ(rulesOf(cellOf(along)), path);
  EXPECT_THAT(path, ElementsAre(HasSubstr("via /+d.items[1,1]")));
  EXPECT_THAT(rulesOf(cellOf(both)), ElementsAre(before.front(), path.front()));
  EXPECT_THAT(rulesOf(cellOf(twice)),
              ElementsAre(before.front(), path.front(), before.front()));
  // One VQL wrote goes in as well, with the shape it holds inside.
  const auto written =
      handleOf("let $s := { +d.tag: { +d.sub, !d.items } } return $s");
  const auto rules = rulesOf(written);
  EXPECT_EQ(rulesOf(cellOf(made("combine", {refTo(written), tagged}))),
            (std::vector{rules.front(), before.front()}));
  EXPECT_EQ(rulesOf(written), rules);
}

TEST_F(StdShapeTest, VqlUsesAShapeTheLibraryMade) {
  engine.setVariable("s",
                     cellOf(made("has_value", {text("d.tag"), text("red")})));
  const auto found = engine.tryExecute("##/+d.items[$s]");
  ASSERT_TRUE(found) << found.error().message;
  EXPECT_THAT(*found, ElementsAre(a, c, d));
}

// -- what a shape says of a cell ----------------------------------------------

TEST_F(StdShapeTest, HoldsSelectAndFirstGiveTheAnswersOfTheOpcode) {
  const std::vector<CellRef> anchors{core.home(), a, b, c, d};
  for (const char *query : corpus) {
    SCOPED_TRACE(query);
    const auto handle = handleOf(query);
    std::vector<CellRef> held;
    for (const CellRef item : {a, b, c, d}) {
      const auto want = direct(item, handle);
      ASSERT_TRUE(want.execution.success) << want.execution.errorMessage;
      EXPECT_EQ(holds(item, refTo(handle)), want.holds);
      if (want.holds == true) held.push_back(item);
    }
    // Every anchor: home, then each item, so each suffix of the rank is
    // searched and an empty one finds nothing.
    for (std::size_t at = 0; at < anchors.size(); ++at) {
      std::vector<CellRef> want;
      for (std::size_t next = at + 1; next < anchors.size() && want.empty();
           ++next)
        if (std::ranges::contains(held, anchors[next]))
          want.push_back(anchors[next]);
      EXPECT_EQ(first(anchors[at], refTo(handle)), want);
    }
  }
  const auto red = made("has_value", {text("d.tag"), text("red")});
  EXPECT_THAT(cells("first", {refTo(d), red, text("-d.items")}),
              ElementsAre(c));
}

TEST_F(StdShapeTest, ApplyLinksWhatTheShapeNames) {
  const auto shape =
      made("open",
           {made("combine", {made("has_value", {text("d.tag"), text("green")}),
                             made("fallback", {text("d.size"), num(3)})})});
  EXPECT_THAT(cells("apply", {refTo(a), shape}), ElementsAre(a));
  const auto size = engine.resolveDimension("d.size");
  EXPECT_EQ(arena.textOf(*arena.linked(a, tag, DimVector::POS)), "green");
  EXPECT_EQ(core.render(*arena.linked(a, size, DimVector::POS)), num(3));
  EXPECT_EQ(arena.linked(a, items, DimVector::POS), b);
  const auto larger =
      made("open", {made("fallback", {text("d.size"), num(9)})});
  EXPECT_THAT(cells("apply", {refTo(a), larger}), ElementsAre(a));
  EXPECT_EQ(core.render(*arena.linked(a, size, DimVector::POS)), num(3));
}

TEST_F(StdShapeTest, ProjectCopiesTheLinksTheShapeKeeps) {
  const auto copies =
      cells("project", {refTo(b), made("has", {text("d.tag")})});
  ASSERT_EQ(copies.size(), 1U);
  EXPECT_NE(copies.front(), b);
  EXPECT_FALSE(arena.linked(copies.front(), items, DimVector::POS));
  const auto kept = arena.linked(copies.front(), tag, DimVector::POS);
  ASSERT_TRUE(kept);
  EXPECT_EQ(arena.textOf(*kept), "blue");
  EXPECT_NE(kept, arena.linked(b, tag, DimVector::POS));
  EXPECT_THAT(refusal("project",
                      {refTo(b), made("has_value", {text("d.tag"), num(1)})}),
              HasSubstr("project accepts dimension masks"));
}

TEST_F(StdShapeTest, ReachWalksAPathFromEachCell) {
  const auto next = made("step", {text("d.items")});
  EXPECT_THAT(cells("reach", {refTo(a), next}), ElementsAre(b, c, d));
  EXPECT_THAT(cells("reach", {refTo(a), made("step_between",
                                             {refTo(items), num(2), num(3)})}),
              ElementsAre(c, d));
  const auto tags =
      made("join", {made("step_between", {text("d.items"), num(1), num(1)}),
                    made("step", {text("d.tag")})});
  EXPECT_THAT(cells("reach", {refTo(a), tags}),
              ElementsAre(*arena.linked(b, tag, DimVector::POS)));
}

TEST_F(StdShapeTest, AStepKeepsAWholeDoubleBoundAsAnInteger) {
  const auto between =
      made("step_between", {text("d.items"), CellValue{2.0}, CellValue{3.0}});
  EXPECT_EQ(stepsOf(cellOf(between)), "/+d.items[2,3]");
  EXPECT_THAT(cells("reach", {refTo(a), between}), ElementsAre(c, d));
  const auto from = made("step_at", {text("d.items"), CellValue{-1.0}});
  EXPECT_EQ(stepsOf(cellOf(from)), "/+d.items[-1]");
  EXPECT_THAT(cells("reach", {refTo(a), from}), ElementsAre(d));
  // The ends of the Int64 range, as an Int64 and as the Double -2^63.
  constexpr auto largest  = std::numeric_limits<std::int64_t>::max();
  constexpr auto smallest = std::numeric_limits<std::int64_t>::min();
  EXPECT_EQ(stepsOf(cellOf(made("step_at", {text("d.items"), num(largest)}))),
            "/+d.items[" + std::to_string(largest) + "]");
  EXPECT_EQ(stepsOf(cellOf(
                made("step_at", {text("d.items"),
                                 CellValue{static_cast<double>(smallest)}}))),
            "/+d.items[" + std::to_string(smallest) + "]");
}

TEST_F(StdShapeTest, AStepRefusesADoubleBoundNoInt64Holds) {
  const double beyond = -static_cast<double>(
      std::numeric_limits<std::int64_t>::min());
  for (const double bad :
       {2.5, -0.5, beyond, -beyond * 2, std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::quiet_NaN()}) {
    SCOPED_TRACE(bad);
    EXPECT_THAT(refusal("step_at", {text("d.items"), CellValue{bad}}),
                HasSubstr("whole number an Int64 holds"));
    EXPECT_THAT(
        refusal("step_between", {text("d.items"), num(1), CellValue{bad}}),
        HasSubstr("whole number an Int64 holds"));
  }
}

// -- refusals and limits ------------------------------------------------------

TEST_F(StdShapeTest, WhatIsNotAShapeOrAPathIsRefusedByName) {
  const auto path  = made("step", {text("d.items")});
  const auto shape = made("has", {text("d.tag")});
  for (const CellValue &bad : {refTo(b), path}) {
    EXPECT_THAT(refusal("holds", {refTo(a), bad}),
                HasSubstr("not a shape handle"));
    EXPECT_THAT(refusal("first", {refTo(a), bad, text("d.items")}),
                HasSubstr("not a shape handle"));
    EXPECT_THAT(refusal("combine", {shape, bad}),
                HasSubstr("std:shape combine: an argument is not a shape"));
  }
  EXPECT_THAT(refusal("join", {path, shape}),
              HasSubstr("std:shape join: an argument is not a path"));
  EXPECT_THAT(refusal("reach", {refTo(a), shape}),
              HasSubstr("not a path handle"));
  EXPECT_THAT(refusal("first", {refTo(a), shape, text("~d.items")}),
              HasSubstr("a search goes one way"));
  EXPECT_THAT(refusal("step_at", {text("d.items"), text("x")}),
              HasSubstr("is a number"));
  EXPECT_THAT(refusal("has", {num(3)}), HasSubstr("name"));
  EXPECT_THAT(refusal("fallback", {text("d.tag"), shape}),
              HasSubstr("not a plain value"));
}

TEST_F(StdShapeTest, VqlTestsAShapeOnlyKnownWhenTheQueryRuns) {
  // The library makes the shape while the query runs, so the compiler has no
  // rules to write out: the bare test reads them from the cells.
  const std::string with =
      "import \"std:shape\" (has, has_value); "
      "import \"std:list\" (map, range); "
      "def of($t) := has_value(\"d.tag\", $t); "
      "def pick($s) := ##/+d.items[$s]; "
      "def two($k) := map(\\($n) has(\"d.tag\"), range(2)); ";
  const std::vector<CellRef> red{a, c, d};
  const auto run = [&](const std::string &query) {
    const auto found = engine.tryExecute(with + query);
    EXPECT_TRUE(found) << query << ": " << (found ? "" : found.error().message);
    return found.value_or(std::vector<CellRef>{});
  };
  for (const std::string query :
       {"let $s := of(\"red\"); return ##/+d.items[$s]",
        "##/+d.items[of(\"red\")]",
        "##/+d.items[has_value(\"d.tag\", \"red\")]", "pick(of(\"red\"))",
        "pick({ +d.tag: \"red\" })", "##/+d.items[not of(\"blue\")]",
        "let $f := \\($t) of($t); return ##/+d.items[$f(\"red\")]",
        "let $s := of(\"red\"); for $x in ##/+d.items where $s return $x"}) {
    SCOPED_TRACE(query);
    EXPECT_EQ(run(query), red);
  }
  for (const std::string query :
       {"##/+d.items[$s]", "any(##/+d.items, $s)", "##/+d.items[two(1)]",
        "any(##/+d.items, two(1))",
        "##/+d.items[map(\\($n) has(\"d.tag\"), range(2))]"}) {
    SCOPED_TRACE(query);
    const auto refused = engine.tryExecute(
        with + "let $s := map(\\($n) has(\"d.tag\"), range(2)); return " +
        query);
    ASSERT_FALSE(refused);
    EXPECT_THAT(refused.error().message, HasSubstr("names several shapes"));
  }
  // A plain value keeps its truth.
  EXPECT_EQ(run("pick(1)"), (std::vector<CellRef>{a, b, c, d}));
  EXPECT_EQ(run("pick(0)"), std::vector<CellRef>{});
  const auto truth = [&](const std::string &query) {
    const auto found = run(query);
    return found.size() == 1 && *core.render(found.front()) == CellValue{true};
  };
  EXPECT_TRUE(truth("any(##/+d.items, of(\"blue\"))"));
  EXPECT_FALSE(truth("all(##/+d.items, of(\"red\"))"));
  EXPECT_TRUE(truth("let $s := has(\"d.tag\"); return all(##/+d.items, $s)"));
  EXPECT_TRUE(truth("let $s := has(\"d.no\"); return none(##/+d.items, $s)"));
}

TEST_F(StdShapeTest, AStaleOrMissingWitnessRefusesByName) {
  const auto inner   = made("has", {text("d.sub")});
  const auto outer   = made("has_value", {text("d.tag"), inner});
  const auto witness = [&](const CellValue &of) {
    return *arena.linked(cellOf(of), shapeDims().epoch, DimVector::POS);
  };
  ASSERT_TRUE(
      arena.setValueBits(witness(inner), xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refusal("holds", {refTo(a), inner}),
              HasSubstr("released and its number reused"));
  EXPECT_THAT(refusal("holds", {refTo(b), outer}),
              HasSubstr("nested in a handle"));
  EXPECT_THAT(refusal("combine", {inner, inner}), HasSubstr("was released"));
  ASSERT_TRUE(arena.unlink(cellOf(outer), shapeDims().epoch, DimVector::POS)
                  .has_value());
  EXPECT_THAT(refusal("holds", {refTo(a), outer}),
              HasSubstr("no epoch witness"));
}

TEST_F(StdShapeTest, TheHostsCeilingsHold) {
  const auto one   = made("has", {text("d.tag")});
  const auto two   = made("combine", {one, one});
  const auto deep  = made("has_value", {text("d.tag"), one});
  const auto next  = made("step", {text("d.items")});
  const auto steps = made("join", {next, next});
  EXPECT_EQ(holds(a, two), true);
  vm.setShapeLimits({.maxRules = 1, .maxDepth = 0, .maxPathSteps = 1});
  EXPECT_EQ(holds(a, one), true);
  EXPECT_THAT(refusal("holds", {refTo(a), two}),
              HasSubstr("exceeds maximum size 1 rules"));
  EXPECT_THAT(refusal("apply", {refTo(a), two}),
              HasSubstr("exceeds maximum size 1 rules"));
  EXPECT_THAT(refusal("project", {refTo(a), two}),
              HasSubstr("exceeds maximum size 1 rules"));
  EXPECT_THAT(refusal("holds", {refTo(a), deep}),
              HasSubstr("maximum nesting depth 0"));
  EXPECT_THAT(refusal("reach", {refTo(a), steps}),
              HasSubstr("vortex.path.max_steps"));
}

} // namespace
