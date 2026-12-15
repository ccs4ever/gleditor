// Inline templates (vortex-vql-scalar-extraction.md §3, §4; extensions §11,
// OAF-19): the legality predicate over the opcode table and its golden file,
// the descriptor of an InlineTemplate, verify's checks over a template's graph,
// the compiler entry expandTemplate, and the extension gate. There is no
// in-tree consumer, so the path is the one extensions §12.2 names: a
// hand-built template module, expanded into a compiler's core and run, against
// the same graph written out by hand.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_extensions.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/module_template.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "module_package_support.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;
using ::testing::HasSubstr;

constexpr std::string_view kGolden = "tests/samples/vortex/template_legal.txt";

// -- the predicate over the opcode table -----------------------------------

/// One line per row, the golden file's format: ordinal, the enumerator's
/// spelling, and `legal` or the name of the first conjunct that refuses it.
std::string classification() {
  std::ostringstream out;
  for (const auto &row : opcodeTable) {
    out << static_cast<std::size_t>(row.kind) << ' ' << row.identifier << ' ';
    if (const auto why = templateRefusal(row))
      out << templateRefusalName(*why);
    else
      out << "legal";
    out << '\n';
  }
  return out.str();
}

OpcodeInfo legalRow() {
  OpcodeInfo row{};
  row.kind         = OpcodeKind::Add;
  row.meshRunnable = true;
  return row;
}

TEST(ModuleTemplatePredicateTest, EveryRowIsClassifiedInTheGoldenFile) {
  std::ifstream in{std::string{kGolden}, std::ios::binary};
  ASSERT_TRUE(in) << "missing " << kGolden;
  const std::string golden{std::istreambuf_iterator<char>{in}, {}};
  EXPECT_EQ(classification(), golden)
      << "a row was added or its flags changed: classify it in " << kGolden
      << " after reading why the predicate answers as it does. Actual:\n"
      << classification();
}

TEST(ModuleTemplatePredicateTest, ARowThatMeetsEveryConjunctIsLegal) {
  EXPECT_FALSE(templateRefusal(legalRow()));
  EXPECT_TRUE(templateLegal(legalRow()));
  for (const auto kind :
       {OpcodeKind::Add, OpcodeKind::Eq, OpcodeKind::Jump, OpcodeKind::Branch,
        OpcodeKind::Assert, OpcodeKind::Nop})
    EXPECT_TRUE(templateLegal(opcodeInfo(kind))) << opcodeInfo(kind).name;
}

TEST(ModuleTemplatePredicateTest, EachExcludedRowIsRefusedByTheList) {
  for (const OpcodeKind kind : kTemplateExcluded) {
    EXPECT_EQ(templateRefusal(opcodeInfo(kind)), TemplateRefusal::Excluded)
        << opcodeInfo(kind).name;
  }
  // The list is why they are refused: a predicate over the flags alone would
  // admit Return and Halt, which are mesh-runnable and Plain.
  for (const OpcodeKind kind : {OpcodeKind::Return, OpcodeKind::Halt}) {
    auto row = opcodeInfo(kind);
    row.kind = OpcodeKind::Add; // out of the list
    EXPECT_TRUE(templateLegal(row)) << "the flags of " << opcodeInfo(kind).name;
  }
}

TEST(ModuleTemplatePredicateTest, IsAbsentFailsOnItsOwnFlags) {
  EXPECT_EQ(templateRefusal(opcodeInfo(OpcodeKind::IsAbsent)),
            TemplateRefusal::NotMeshRunnable);
  EXPECT_TRUE(opcodeInfo(OpcodeKind::IsAbsent).readsHostState);
}

TEST(ModuleTemplatePredicateTest, EachConjunctRefusesByItsName) {
  const auto with = [](const auto &edit) {
    auto row = legalRow();
    edit(row);
    return templateRefusal(row);
  };
  EXPECT_EQ(with([](OpcodeInfo &r) { r.meshRunnable = false; }),
            TemplateRefusal::NotMeshRunnable);
  EXPECT_EQ(with([](OpcodeInfo &r) { r.family = Family::Frame; }),
            TemplateRefusal::NotPlain);
  EXPECT_EQ(with([](OpcodeInfo &r) { r.stream = true; }),
            TemplateRefusal::Stream);
  EXPECT_EQ(with([](OpcodeInfo &r) { r.readsHostState = true; }),
            TemplateRefusal::ReadsHostState);
  EXPECT_EQ(with([](OpcodeInfo &r) { r.sourceMutatingFrom = 1; }),
            TemplateRefusal::SourceMutating);
  // The two conjuncts that read PR-25's fields.
  EXPECT_EQ(with([](OpcodeInfo &r) { r.extension = "ext.later"; }),
            TemplateRefusal::Extension);
  EXPECT_EQ(with([](OpcodeInfo &r) { r.requiresService = "service.x"; }),
            TemplateRefusal::RequiresService);
  EXPECT_EQ(with([](OpcodeInfo &r) {
              r.kind          = OpcodeKind::BranchFalseCell;
              r.controlTarget = ControlTarget{.operand = 1, .transfers = true};
            }),
            TemplateRefusal::ControlTarget);
  // A Jump and a Branch keep their target.
  for (const auto kind : {OpcodeKind::Jump, OpcodeKind::Branch})
    EXPECT_FALSE(with([&](OpcodeInfo &r) {
      r.kind          = kind;
      r.controlTarget = ControlTarget{.operand = 0, .transfers = true};
    })) << opcodeInfo(kind).name;
}

TEST(ModuleTemplatePredicateTest, TheNamesAreDistinctAndNonEmpty) {
  std::set<std::string_view> names;
  for (const auto why :
       {TemplateRefusal::Excluded, TemplateRefusal::NotMeshRunnable,
        TemplateRefusal::NotPlain, TemplateRefusal::Stream,
        TemplateRefusal::ReadsHostState, TemplateRefusal::SourceMutating,
        TemplateRefusal::Extension, TemplateRefusal::RequiresService,
        TemplateRefusal::ControlTarget}) {
    EXPECT_FALSE(templateRefusalName(why).empty());
    names.insert(templateRefusalName(why));
  }
  EXPECT_EQ(names.size(), 9U);
}

// -- the pieces that build templates
// -------------------------------------------

/// A template under construction in @p E's core: the Nop head carries the
/// slots on its wings, and `emit` appends the body to its spin chain. Works on
/// an Engine and on an AbiFixture, which both have `arena`, `core` and `vm`.
template <class E> struct TemplateBuilder {
  E &engine;
  CellRef head;
  CellRef tail;
  std::vector<CellRef> cells; ///< the head and every op, for addOp

  explicit TemplateBuilder(E &e)
      : engine(e), head(e.vm.mintOpcode(OpcodeKind::Nop, "#TEMPLATE")),
        tail(head), cells{head} {}

  CellRef formal() {
    const CellRef cell = engine.arena.makeCell();
    engine.core.bindInput(head, cell);
    return cell;
  }
  CellRef result() {
    const CellRef cell = engine.arena.makeCell();
    engine.core.bindOutput(head, cell);
    return cell;
  }
  CellRef slot() { return engine.arena.makeCell(); }
  CellRef constant(const std::int64_t value) {
    return engine.arena.makeScalarCell(value);
  }
  CellRef flag(const bool value) { return engine.arena.makeScalarCell(value); }

  /// An op of the module that no chain reaches: a control target outside the
  /// template.
  CellRef stray(const OpcodeKind kind) {
    const CellRef op = engine.vm.mintOpcode(kind, "#STRAY");
    cells.push_back(op);
    return op;
  }
  CellRef emit(const OpcodeKind kind,
               const std::initializer_list<CellRef> in  = {},
               const std::initializer_list<CellRef> out = {}) {
    const CellRef op = engine.vm.mintOpcode(kind, "#T");
    for (const CellRef cell : in) engine.core.bindInput(op, cell);
    for (const CellRef cell : out) engine.core.bindOutput(op, cell);
    EXPECT_TRUE(
        engine.arena.link(tail, engine.core.dims().spin, DimVector::POS, op));
    tail = op;
    cells.push_back(op);
    return op;
  }
  CellRef join() { return emit(OpcodeKind::Nop); }
  /// The control target of a Jump or Branch, bound after the target exists.
  void aim(const CellRef op, const CellRef target) {
    engine.core.bindInput(op, target);
  }

  /// A builder over every cell, naming the template `t` once exported.
  ModuleBuilder module(const std::string &path             = "lib:template",
                       const std::optional<bool> extension = true) {
    auto made = ModuleBuilder::create(engine.core, path, "1.0");
    EXPECT_TRUE(made) << made.error().message;
    const auto def = made->addDefinition(head);
    EXPECT_TRUE(def);
    for (const CellRef cell : cells) EXPECT_TRUE(made->addOp(cell));
    if (extension)
      EXPECT_TRUE(made->addExtension(std::string{kInlineTemplatesExtension},
                                     *extension));
    return std::move(*made);
  }
};

RoutineDescriptor templateRoutine(const std::size_t formals,
                                  const std::size_t results = 1) {
  RoutineDescriptor routine{.convention = CallConvention::InlineTemplate};
  for (std::size_t i = 0; i < formals; ++i)
    routine.parameters.push_back(
        {.name = "p" + std::to_string(i), .cls = ParamClass::Slot});
  for (std::size_t i = 0; i < results; ++i)
    routine.results.push_back(
        {.cls = ParamClass::Slot, .arity = ResultArity::ExactlyOne});
  return routine;
}

Result<void> exportTemplate(ModuleBuilder &builder,
                            const RoutineDescriptor &routine,
                            const SymbolKind kind = SymbolKind::Routine) {
  return builder.addExport({.key        = std::string("t"),
                            .kind       = kind,
                            .definition = DefinitionRef{0},
                            .routine    = routine});
}

/// `out = a + b`: the two-instruction template of the verification path.
struct AddTemplate {
  CellRef a, b, out;
};
template <class E> AddTemplate addBody(TemplateBuilder<E> &t) {
  AddTemplate slots{.a = t.formal(), .b = t.formal(), .out = t.result()};
  t.emit(OpcodeKind::Add, {slots.a, slots.b}, {slots.out});
  t.join();
  return slots;
}

/// What verify says of the one template the builder holds.
template <class E>
std::optional<Fault> verifyOf(E &engine, ModuleBuilder &builder,
                              const std::size_t formals = 1) {
  EXPECT_TRUE(exportTemplate(builder, templateRoutine(formals)));
  const auto built = builder.build();
  EXPECT_TRUE(built) << built.error().message;
  const auto dims = findModuleDimensions(engine.core);
  EXPECT_TRUE(dims);
  const auto info = readModuleInfo(engine.vm, *dims, built->module);
  EXPECT_TRUE(info) << info.error().message;
  return verifyInlineTemplates(engine.vm, built->module, *info);
}

void expectRefusal(const std::optional<Fault> &refusal,
                   const std::string_view needle) {
  ASSERT_TRUE(refusal.has_value()) << "expected a refusal naming " << needle;
  EXPECT_EQ(refusal->kind, FaultKind::Malformed);
  EXPECT_EQ(refusalOf(*refusal), RefusalReason::MalformedDescriptor);
  EXPECT_THAT(refusal->message, HasSubstr(std::string{needle}));
}

const ExtensionDetail *extensionOf(const Fault &fault) {
  return std::get_if<ExtensionDetail>(&fault.detail);
}

// -- the descriptor
// ------------------------------------------------------------

TEST(ModuleTemplateDescriptorTest, TheEnumeratorsAreAppendedAfterTheCoreOnes) {
  EXPECT_EQ(static_cast<int>(CallConvention::InlineTemplate), 4);
  EXPECT_EQ(kCallConventionCount, 5);
  EXPECT_EQ(static_cast<int>(ParamClass::Slot), 3);
  EXPECT_EQ(kParamClassCount, 4);
  // The ordinals a persisted module already holds do not move.
  EXPECT_EQ(static_cast<int>(CallConvention::FrameRoutine), 0);
  EXPECT_EQ(static_cast<int>(CallConvention::Host), 3);
  EXPECT_EQ(static_cast<int>(ParamClass::Groups), 2);
}

TEST(ModuleTemplateDescriptorTest,
     ATemplatesDescriptorRoundTripsThroughTheCells) {
  Engine engine;
  TemplateBuilder t{engine};
  addBody(t);
  auto builder       = t.module();
  const auto routine = templateRoutine(2);
  ASSERT_TRUE(exportTemplate(builder, routine));
  const auto built = builder.build();
  ASSERT_TRUE(built) << built.error().message;
  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  const auto info = readModuleInfo(engine.vm, *dims, built->module);
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_EQ(info->exports.size(), 1U);
  EXPECT_EQ(info->exports[0].kind, SymbolKind::Routine);
  ASSERT_TRUE(info->exports[0].routine);
  EXPECT_EQ(*info->exports[0].routine, routine);
  ASSERT_EQ(info->extensions.size(), 1U);
  EXPECT_EQ(info->extensions[0],
            (ExtensionRequirement{.id = std::string{kInlineTemplatesExtension},
                                  .required = true}));
}

TEST(ModuleTemplateDescriptorTest, ATemplateThatIsReadAgainIsTheSameModuleId) {
  const auto idOf = [] {
    Engine engine;
    TemplateBuilder t{engine};
    addBody(t);
    auto builder = t.module();
    EXPECT_TRUE(exportTemplate(builder, templateRoutine(2)));
    const auto built = builder.build();
    EXPECT_TRUE(built);
    return built->id;
  };
  EXPECT_EQ(idOf(), idOf());
}

TEST(ModuleTemplateDescriptorTest,
     TheBuilderRefusesADescriptorThatBreaksTheShape) {
  const auto refusalOfEdit = [](const auto &edit,
                                const SymbolKind kind = SymbolKind::Routine) {
    Engine engine;
    TemplateBuilder t{engine};
    addBody(t);
    auto builder = t.module();
    auto routine = templateRoutine(2);
    edit(routine);
    return exportTemplate(builder, routine, kind);
  };
  const auto refuses = [&](const auto &edit, const std::string_view needle,
                           const SymbolKind kind = SymbolKind::Routine) {
    const auto done = refusalOfEdit(edit, kind);
    ASSERT_FALSE(done) << needle;
    EXPECT_EQ(done.error().kind, FaultKind::Malformed);
    EXPECT_EQ(refusalOf(done.error()), RefusalReason::MalformedDescriptor);
    EXPECT_THAT(done.error().message, HasSubstr(std::string{needle}));
  };
  refuses([](RoutineDescriptor &r) { r.parameters[0].cls = ParamClass::Cell; },
          "is a Slot");
  refuses([](RoutineDescriptor &r) { r.results[0].cls = ParamClass::Stream; },
          "is a Slot");
  refuses(
      [](RoutineDescriptor &r) {
        r.parameters[1].presence = Presence::Optional;
      },
      "Required");
  refuses(
      [](RoutineDescriptor &r) {
        r.parameters[0].defaultEntry = DefinitionRef{0};
      },
      "no default");
  refuses(
      [](RoutineDescriptor &r) { r.results[0].arity = ResultArity::ZeroOrOne; },
      "ExactlyOne");
  refuses([](RoutineDescriptor &r) { r.captures.push_back({.name = "c"}); },
          "captures nothing");
  refuses([](RoutineDescriptor &r) { r.namedActuals = NamedActuals::Accept; },
          "named actuals");
  refuses([](RoutineDescriptor &r) { r.yield = YieldPoint{.haltOp = {0}}; },
          "yield");
  // A Generator has no InlineTemplate convention at all.
  refuses([](RoutineDescriptor &) {}, "convention its kind does not allow",
          SymbolKind::Generator);
  refuses([](RoutineDescriptor &) {}, "convention its kind does not allow",
          SymbolKind::ClosureTemplate);
}

TEST(ModuleTemplateDescriptorTest, NoOtherRoutineNamesASlot) {
  for (const auto convention :
       {CallConvention::WingRoutine, CallConvention::FrameRoutine}) {
    Engine engine;
    TemplateBuilder t{engine};
    addBody(t);
    auto builder = t.module();
    RoutineDescriptor routine{.convention = convention};
    routine.parameters.push_back({.cls = ParamClass::Slot});
    const auto done = exportTemplate(builder, routine);
    ASSERT_FALSE(done);
    EXPECT_THAT(done.error().message, HasSubstr("Slot port belongs"));
  }
}

TEST(ModuleTemplateDescriptorTest,
     VerifyAsksTheSameRulesOfADescriptorFromAnotherProducer) {
  Engine engine;
  TemplateBuilder t{engine};
  addBody(t);
  auto builder = t.module();
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
  const auto built = builder.build();
  ASSERT_TRUE(built) << built.error().message;
  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  auto info = readModuleInfo(engine.vm, *dims, built->module);
  ASSERT_TRUE(info) << info.error().message;
  EXPECT_FALSE(verifyInlineTemplates(engine.vm, built->module, *info));

  auto cell                                  = *info;
  cell.exports[0].routine->parameters[0].cls = ParamClass::Cell;
  expectRefusal(verifyInlineTemplates(engine.vm, built->module, cell),
                "is a Slot");
  auto kind            = *info;
  kind.exports[0].kind = SymbolKind::Generator;
  expectRefusal(verifyInlineTemplates(engine.vm, built->module, kind),
                "is a Routine");
  auto wing                           = *info;
  wing.exports[0].routine->convention = CallConvention::WingRoutine;
  expectRefusal(verifyInlineTemplates(engine.vm, built->module, wing),
                "Slot port belongs");
  auto slots = *info;
  slots.exports[0].routine->parameters.pop_back();
  expectRefusal(verifyInlineTemplates(engine.vm, built->module, slots),
                "its head carries 2 formal and 1 result slots");
}

// -- verify over the graph
// -------------------------------------------------------

TEST(ModuleTemplateVerifyTest, TheAddTemplateVerifies) {
  Engine engine;
  TemplateBuilder t{engine};
  addBody(t);
  auto builder       = t.module();
  const auto refusal = verifyOf(engine, builder, 2);
  EXPECT_FALSE(refusal) << (refusal ? refusal->message : "");
}

TEST(ModuleTemplateVerifyTest, ABranchingTemplateWithOneWritePerPathVerifies) {
  Engine engine;
  TemplateBuilder t{engine};
  const CellRef c      = t.formal();
  const CellRef a      = t.formal();
  const CellRef out    = t.result();
  const CellRef zero   = t.constant(0);
  const CellRef one    = t.constant(1);
  const CellRef branch = t.emit(OpcodeKind::Branch, {c});
  t.emit(OpcodeKind::Add, {a, zero}, {out});
  const CellRef jump = t.emit(OpcodeKind::Jump);
  const CellRef then = t.emit(OpcodeKind::Add, {a, one}, {out});
  const CellRef end  = t.join();
  t.aim(branch, then);
  t.aim(jump, end);
  auto builder       = t.module();
  const auto refusal = verifyOf(engine, builder, 2);
  EXPECT_FALSE(refusal) << (refusal ? refusal->message : "");
}

TEST(ModuleTemplateVerifyTest, AnAssertThatAlwaysRefusesEndsItsPath) {
  // Past the Assert nothing writes the result, but nothing runs past it.
  Engine engine;
  TemplateBuilder t{engine};
  const CellRef a      = t.formal();
  const CellRef out    = t.result();
  const CellRef branch = t.emit(OpcodeKind::Branch, {a});
  t.emit(OpcodeKind::Assert, {t.flag(false)});
  const CellRef jump  = t.emit(OpcodeKind::Jump);
  const CellRef write = t.emit(OpcodeKind::Add, {a, a}, {out});
  const CellRef end   = t.join();
  t.aim(branch, write);
  t.aim(jump, end);
  auto builder       = t.module();
  const auto refusal = verifyOf(engine, builder);
  EXPECT_FALSE(refusal) << (refusal ? refusal->message : "");
}

TEST(ModuleTemplateVerifyTest,
     ARowTheTableRefusesIsRefusedByItsReasonAndItsName) {
  // Every excluded row, and the first row of each other conjunct that has one.
  std::vector<OpcodeKind> kinds(kTemplateExcluded.begin(),
                                kTemplateExcluded.end());
  std::set<TemplateRefusal> seen{TemplateRefusal::Excluded};
  for (const auto &row : opcodeTable) {
    const auto why = templateRefusal(row);
    if (why && seen.insert(*why).second) kinds.push_back(row.kind);
  }
  for (const auto why :
       {TemplateRefusal::NotMeshRunnable, TemplateRefusal::NotPlain,
        TemplateRefusal::SourceMutating})
    EXPECT_TRUE(seen.contains(why)) << templateRefusalName(why);
  EXPECT_GE(kinds.size(), 12U);
  for (const OpcodeKind kind : kinds) {
    Engine engine;
    TemplateBuilder t{engine};
    const CellRef a   = t.formal();
    const CellRef out = t.result();
    t.emit(kind);
    t.emit(OpcodeKind::Add, {a, a}, {out});
    t.join();
    auto builder    = t.module();
    const auto &row = opcodeInfo(kind);
    expectRefusal(verifyOf(engine, builder),
                  std::string{row.name} + " is not legal in a template: " +
                      std::string{templateRefusalName(*templateRefusal(row))});
  }
}

TEST(ModuleTemplateVerifyTest,
     TheNamedRefusalsAreReturnAndHaltAndFailAndCutAndIsAbsent) {
  const std::vector<std::pair<OpcodeKind, std::string>> named{
      {OpcodeKind::Return, "excluded"},
      {OpcodeKind::Halt, "excluded"},
      {OpcodeKind::Fail, "excluded"},
      {OpcodeKind::Cut, "excluded"},
      {OpcodeKind::Call, "excluded"},
      {OpcodeKind::Choice, "excluded"},
      {OpcodeKind::IsAbsent, "not-mesh-runnable"},
      {OpcodeKind::Clone, "source-mutating"}};
  for (const auto &[kind, why] : named) {
    Engine engine;
    TemplateBuilder t{engine};
    const CellRef a   = t.formal();
    const CellRef out = t.result();
    t.emit(kind, {a});
    t.emit(OpcodeKind::Add, {a, a}, {out});
    t.join();
    auto builder = t.module();
    expectRefusal(verifyOf(engine, builder), why);
  }
}

struct ShapeCase {
  std::string name;
  std::string needle;
  std::function<void(TemplateBuilder<Engine> &, CellRef a, CellRef out)> shape;
};

TEST(ModuleTemplateVerifyTest, AGraphThatBreaksARuleIsRefusedByThatRule) {
  using T = TemplateBuilder<Engine>;
  const std::vector<ShapeCase> cases{
      {"a free reference", "a free reference",
       [](T &t, CellRef a, CellRef out) {
         t.emit(OpcodeKind::Add, {a, t.slot()}, {out});
         t.join();
       }},
      {"a reference cell is no constant", "a free reference",
       [](T &t, CellRef a, CellRef out) {
         const CellRef other = t.slot();
         const auto holder   = t.engine.core.makeReference(other);
         t.emit(OpcodeKind::Add, {a, *holder}, {out});
         t.join();
       }},
      {"a write to a formal", "writes a formal slot",
       [](T &t, CellRef a, CellRef out) {
         t.emit(OpcodeKind::Add, {a, a}, {a});
         t.emit(OpcodeKind::Add, {a, a}, {out});
         t.join();
       }},
      {"a result that is never written", "exactly once",
       [](T &t, CellRef, CellRef) { t.join(); }},
      {"a result that is written twice", "exactly once",
       [](T &t, CellRef a, CellRef out) {
         t.emit(OpcodeKind::Add, {a, a}, {out});
         t.emit(OpcodeKind::Add, {a, a}, {out});
         t.join();
       }},
      {"a result written on one arm only", "exactly once",
       [](T &t, CellRef a, CellRef out) {
         const CellRef branch = t.emit(OpcodeKind::Branch, {a});
         t.emit(OpcodeKind::Add, {a, a}, {out});
         const CellRef jump = t.emit(OpcodeKind::Jump);
         const CellRef then = t.emit(OpcodeKind::Nop);
         const CellRef end  = t.join();
         t.aim(branch, then);
         t.aim(jump, end);
       }},
      {"no Nop join", "last instruction is not the Nop join",
       [](T &t, CellRef a, CellRef out) {
         t.emit(OpcodeKind::Add, {a, a}, {out});
       }},
      {"an operand count the row refuses", "operand count",
       [](T &t, CellRef a, CellRef out) {
         t.emit(OpcodeKind::Branch, {a});
         t.emit(OpcodeKind::Add, {a, a}, {out});
         t.join();
       }},
      {"a control target before its jump", "not a later instruction",
       [](T &t, CellRef a, CellRef out) {
         const CellRef first = t.emit(OpcodeKind::Nop);
         const CellRef jump  = t.emit(OpcodeKind::Jump);
         t.aim(jump, first);
         t.emit(OpcodeKind::Add, {a, a}, {out});
         t.join();
       }},
      {"a control target outside the template", "outside the template",
       [](T &t, CellRef a, CellRef out) {
         const CellRef jump = t.emit(OpcodeKind::Jump);
         t.aim(jump, t.stray(OpcodeKind::Nop));
         t.emit(OpcodeKind::Add, {a, a}, {out});
         t.join();
       }},
      {"a precondition", "pre- or postcondition",
       [](T &t, CellRef a, CellRef out) {
         const CellRef op = t.emit(OpcodeKind::Add, {a, a}, {out});
         t.engine.core.attachPrecondition(
             op, t.engine.vm.mintOpcode(OpcodeKind::Nop));
         t.join();
       }},
      {"a body that always refuses", "without refusing",
       [](T &t, CellRef, CellRef) {
         t.emit(OpcodeKind::Assert, {t.flag(false)});
         t.join();
       }},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    Engine engine;
    TemplateBuilder t{engine};
    const CellRef a   = t.formal();
    const CellRef out = t.result();
    c.shape(t, a, out);
    auto builder = t.module();
    expectRefusal(verifyOf(engine, builder), c.needle);
  }
}

TEST(ModuleTemplateVerifyTest, ANonNopHeadIsRefused) {
  Engine engine;
  TemplateBuilder t{engine};
  const CellRef a   = t.formal();
  const CellRef out = t.result();
  const CellRef add = t.emit(OpcodeKind::Add, {a, a}, {out});
  t.join();
  auto made = ModuleBuilder::create(engine.core, "lib:headless", "1.0");
  ASSERT_TRUE(made);
  const auto def = made->addDefinition(add);
  ASSERT_TRUE(def);
  for (const CellRef cell : t.cells) ASSERT_TRUE(made->addOp(cell));
  ASSERT_TRUE(made->addExtension(std::string{kInlineTemplatesExtension}, true));
  ASSERT_TRUE(exportTemplate(*made, templateRoutine(1)));
  const auto built = made->build();
  ASSERT_TRUE(built);
  const auto dims = findModuleDimensions(engine.core);
  const auto info = readModuleInfo(engine.vm, *dims, built->module);
  ASSERT_TRUE(info);
  expectRefusal(verifyInlineTemplates(engine.vm, built->module, *info),
                "not the Nop head");
}

// -- the gate: finish, verifyAndLink and a runtime without the extension
// -------

void enable(AbiFixture &f) {
  f.runtime->enableExtension(std::string{kInlineTemplatesExtension});
}

TEST(ModuleTemplateGateTest,
     ARuntimeWithoutTheExtensionRefusesAModuleThatRequiresItByName) {
  AbiFixture f;
  TemplateBuilder t{f};
  addBody(t);
  auto builder = t.module();
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
  const auto made = builder.finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(made.error().kind, FaultKind::Unsupported);
  const auto *detail = extensionOf(made.error());
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->id, kInlineTemplatesExtension);
}

TEST(ModuleTemplateGateTest, TheSameModuleLoadsOnceTheHostEnablesTheExtension) {
  AbiFixture f;
  enable(f);
  TemplateBuilder t{f};
  addBody(t);
  auto builder = t.module();
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
  const auto made = builder.finish(*f.context, {});
  EXPECT_TRUE(made) << (made ? "" : made.error().message);
}

TEST(ModuleTemplateGateTest,
     AModuleThatNamesAnEnumeratorWithoutRequiringTheExtensionIsMalformed) {
  for (const std::optional<bool> listing :
       {std::optional<bool>{}, std::optional<bool>{false}}) {
    AbiFixture f;
    enable(f);
    TemplateBuilder t{f};
    addBody(t);
    auto builder = t.module("lib:unlisted", listing);
    ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
    const auto made = builder.finish(*f.context, {});
    ASSERT_FALSE(made);
    EXPECT_EQ(made.error().kind, FaultKind::Malformed);
    EXPECT_THAT(made.error().message,
                HasSubstr(std::string{kInlineTemplatesExtension}));
  }
}

TEST(ModuleTemplateGateTest,
     FinishRunsTheLegalityPredicateOverAShippedTemplate) {
  AbiFixture f;
  enable(f);
  TemplateBuilder t{f};
  const CellRef a   = t.formal();
  const CellRef out = t.result();
  t.emit(OpcodeKind::Return);
  t.emit(OpcodeKind::Add, {a, a}, {out});
  t.join();
  auto builder = t.module();
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(1)));
  const auto made = builder.finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(made.error().kind, FaultKind::Malformed);
  EXPECT_THAT(made.error().message,
              HasSubstr("RETURN is not legal in a template: excluded"));
}

/// A template module authored in its own engine and packaged: the route a
/// module takes from another producer.
struct Authored {
  Engine engine;
  Author author;
  xanadu::Store store;
  BuiltModule built;
  std::vector<std::uint8_t> bytes;

  explicit Authored(const std::optional<bool> listing = true) {
    TemplateBuilder t{engine};
    addBody(t);
    auto builder = t.module("lib:authored", listing);
    EXPECT_TRUE(exportTemplate(builder, templateRoutine(2)));
    auto made = builder.build();
    EXPECT_TRUE(made) << made.error().message;
    built = *made;
    authorStore(engine, built.module, store);
    auto package = buildModulePackage(store, author.signer);
    EXPECT_TRUE(package) << package.error().message;
    bytes = bytesOf(*package);
  }

  Result<ModuleHandle> link(AbiFixture &f) const {
    test_support::ScopedTempDir directory("module_template");
    return f.context->verifyAndLink(
        {.bytes = bytes, .directory = directory.path() / "store"}, {});
  }
};

TEST(ModuleTemplateGateTest,
     VerifyAndLinkRefusesAPackagedTemplateByTheExtensionsName) {
  const Authored authored;
  AbiFixture without;
  const auto refused = authored.link(without);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = extensionOf(refused.error());
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->id, kInlineTemplatesExtension);

  AbiFixture with;
  enable(with);
  const auto linked = authored.link(with);
  ASSERT_TRUE(linked) << linked.error().message;
  const auto info = with.context->inspect(*linked);
  ASSERT_TRUE(info);
  EXPECT_EQ(info->id, authored.built.id);
  ASSERT_EQ(info->exports.size(), 1U);
  ASSERT_TRUE(info->exports[0].routine);
  EXPECT_EQ(*info->exports[0].routine, templateRoutine(2));
}

TEST(ModuleTemplateGateTest,
     VerifyAndLinkRefusesAPackagedTemplateThatDoesNotRequireIt) {
  const Authored authored{std::optional<bool>{}};
  AbiFixture f;
  enable(f);
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
  EXPECT_THAT(refused.error().message,
              HasSubstr(std::string{kInlineTemplatesExtension}));
}

/// A published template, resolved: what a compiler holds.
struct Published {
  ModuleHandle module;
  ModuleSetHandle set;
  ModuleId id;
  SymbolHandle symbol;
};
Published publishTemplate(AbiFixture &f, ModuleBuilder &builder,
                          const std::string &path) {
  auto made = builder.finish(*f.context, {});
  EXPECT_TRUE(made) << made.error().message;
  const auto info = f.context->inspect(*made);
  EXPECT_TRUE(info);
  const auto published = f.context->publish(std::nullopt, {&*made, 1}, {});
  EXPECT_TRUE(published) << published.error().message;
  const auto symbol =
      f.context->resolve(published->set, path, ExportKey{std::string("t")});
  EXPECT_TRUE(symbol) << symbol.error().message;
  return {.module = *made,
          .set    = published->set,
          .id     = *info->id,
          .symbol = *symbol};
}

TEST(ModuleTemplateGateTest, BindOfAnInlineTemplateSymbolIsUnsupported) {
  AbiFixture f;
  enable(f);
  TemplateBuilder t{f};
  addBody(t);
  auto builder = t.module("lib:bound");
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
  const auto published = publishTemplate(f, builder, "lib:bound");
  const auto instance = f.context->instantiate(published.set, published.id, {});
  ASSERT_TRUE(instance) << instance.error().message;
  const auto callable = f.context->bind(published.symbol, *instance);
  ASSERT_FALSE(callable);
  EXPECT_EQ(callable.error().kind, FaultKind::Unsupported);
  EXPECT_THAT(callable.error().message, HasSubstr("InlineTemplate"));
}

TEST(ModuleTemplateGateTest, DescribeReturnsTheTemplatesDescriptor) {
  AbiFixture f;
  enable(f);
  TemplateBuilder t{f};
  addBody(t);
  auto builder = t.module("lib:described");
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
  const auto published = publishTemplate(f, builder, "lib:described");
  const auto described = f.context->describe(
      published.set,
      SymbolRef{.module = published.id, .key = ExportKey{std::string("t")}});
  ASSERT_TRUE(described) << described.error().message;
  EXPECT_EQ(described->kind, SymbolKind::Routine);
  ASSERT_TRUE(described->routine);
  EXPECT_EQ(*described->routine, templateRoutine(2));
}

// -- expansion
// ---------------------------------------------------------------------

/// A caller graph in the compiler's core: `Nop`, the spliced instructions, and
/// a Halt, run to its end.
struct Caller {
  Engine &compiler;
  CellRef head;
  CellRef tail;
  explicit Caller(Engine &c)
      : compiler(c), head(c.vm.mintOpcode(OpcodeKind::Nop, "#CALLER")),
        tail(head) {}
  void splice(const TemplateExpansion &expansion) {
    ASSERT_TRUE(compiler.arena.link(tail, compiler.core.dims().spin,
                                    DimVector::POS, expansion.first));
    tail = expansion.last;
  }
  ExecutionResult run() {
    const CellRef halt = compiler.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
    EXPECT_TRUE(compiler.arena.link(tail, compiler.core.dims().spin,
                                    DimVector::POS, halt));
    return compiler.vm.run(compiler.vm.spawnCursor(head), 1000);
  }
};

TEST(ModuleTemplateExpansionTest,
     AnExpandedAddRunsAsTheSameGraphWrittenByHand) {
  AbiFixture f;
  enable(f);
  TemplateBuilder t{f};
  addBody(t);
  auto builder = t.module("lib:add");
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
  const auto published = publishTemplate(f, builder, "lib:add");
  const auto owned     = f.arena.cellCount();

  Engine compiler;
  const CellRef x   = compiler.arena.makeScalarCell(std::int64_t{3});
  const CellRef y   = compiler.arena.makeScalarCell(std::int64_t{4});
  const CellRef out = compiler.arena.makeCell();
  const std::array operands{x, y};
  const std::array results{out};
  const auto expanded =
      expandTemplate(*f.context, published.symbol, compiler.core,
                     {.operands = operands, .results = results});
  ASSERT_TRUE(expanded) << expanded.error().message;
  EXPECT_EQ(f.arena.cellCount(), owned) << "expansion writes only the compiler";

  // Two instructions: the Add and the Nop join, and the head is not cloned.
  EXPECT_EQ(compiler.vm.getOpcodeKind(expanded->first), OpcodeKind::Add);
  EXPECT_EQ(compiler.vm.getOpcodeKind(expanded->last), OpcodeKind::Nop);
  EXPECT_EQ(compiler.arena.linked(expanded->first, compiler.core.dims().spin,
                                  DimVector::POS),
            expanded->last);
  EXPECT_EQ(compiler.core.inputsOf(expanded->first),
            (std::vector<CellRef>{x, y}));
  EXPECT_EQ(compiler.core.outputsOf(expanded->first),
            (std::vector<CellRef>{out}));

  Caller caller{compiler};
  caller.splice(*expanded);
  const auto ran = caller.run();
  EXPECT_TRUE(ran.success) << ran.errorMessage;

  // The same graph written out by hand answers the same.
  const CellRef byHandOut = compiler.arena.makeCell();
  const CellRef hand      = compiler.vm.mintOpcode(OpcodeKind::Add, "#ADD");
  compiler.core.bindInput(hand, x);
  compiler.core.bindInput(hand, y);
  compiler.core.bindOutput(hand, byHandOut);
  const CellRef halt = compiler.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
  ASSERT_TRUE(compiler.arena.link(hand, compiler.core.dims().spin,
                                  DimVector::POS, halt));
  ASSERT_TRUE(compiler.vm.run(compiler.vm.spawnCursor(hand), 1000).success);
  EXPECT_EQ(compiler.arena.asInt64(out), std::optional<std::int64_t>{7});
  EXPECT_EQ(compiler.arena.asInt64(out), compiler.arena.asInt64(byHandOut));
}

TEST(ModuleTemplateExpansionTest,
     TwoExpansionsOfOneTemplateShareNoPrivateSlot) {
  AbiFixture f;
  enable(f);
  TemplateBuilder t{f};
  const CellRef a       = t.formal();
  const CellRef out     = t.result();
  const CellRef scratch = t.slot();
  const CellRef ten     = t.constant(10);
  t.emit(OpcodeKind::Add, {a, ten}, {scratch});
  t.emit(OpcodeKind::Add, {scratch, a}, {out});
  t.join();
  auto builder = t.module("lib:private");
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(1)));
  const auto published = publishTemplate(f, builder, "lib:private");

  Engine compiler;
  const auto expand = [&](const std::int64_t value, CellRef &out) {
    const CellRef actual = compiler.arena.makeScalarCell(value);
    out                  = compiler.arena.makeCell();
    const std::array operands{actual};
    const std::array results{out};
    auto done = expandTemplate(*f.context, published.symbol, compiler.core,
                               {.operands = operands, .results = results});
    EXPECT_TRUE(done) << done.error().message;
    return *done;
  };
  CellRef firstOut  = noCell;
  CellRef secondOut = noCell;
  const auto first  = expand(3, firstOut);
  const auto second = expand(5, secondOut);

  EXPECT_NE(first.first, second.first);
  const auto firstOuts  = compiler.core.outputsOf(first.first);
  const auto secondOuts = compiler.core.outputsOf(second.first);
  ASSERT_EQ(firstOuts.size(), 1U);
  ASSERT_EQ(secondOuts.size(), 1U);
  EXPECT_NE(firstOuts[0], secondOuts[0])
      << "each call site has its own scratch";
  // Each constant is a copy, and neither is the template's.
  const auto firstIns  = compiler.core.inputsOf(first.first);
  const auto secondIns = compiler.core.inputsOf(second.first);
  ASSERT_EQ(firstIns.size(), 2U);
  EXPECT_NE(firstIns[1], secondIns[1]);
  EXPECT_EQ(compiler.arena.asInt64(firstIns[1]),
            std::optional<std::int64_t>{10});
  EXPECT_EQ(compiler.arena.asInt64(secondIns[1]),
            std::optional<std::int64_t>{10});

  Caller caller{compiler};
  caller.splice(first);
  ASSERT_TRUE(compiler.arena.link(first.last, compiler.core.dims().spin,
                                  DimVector::POS, second.first));
  caller.tail    = second.last;
  const auto ran = caller.run();
  EXPECT_TRUE(ran.success) << ran.errorMessage;
  EXPECT_EQ(compiler.arena.asInt64(firstOut), std::optional<std::int64_t>{16});
  EXPECT_EQ(compiler.arena.asInt64(secondOut), std::optional<std::int64_t>{20});
}

TEST(ModuleTemplateExpansionTest, ControlTargetsAreRemappedIntoTheClone) {
  AbiFixture f;
  enable(f);
  TemplateBuilder t{f};
  const CellRef c      = t.formal();
  const CellRef a      = t.formal();
  const CellRef out    = t.result();
  const CellRef zero   = t.constant(0);
  const CellRef one    = t.constant(1);
  const CellRef branch = t.emit(OpcodeKind::Branch, {c});
  t.emit(OpcodeKind::Add, {a, zero}, {out});
  const CellRef jump = t.emit(OpcodeKind::Jump);
  const CellRef then = t.emit(OpcodeKind::Add, {a, one}, {out});
  const CellRef end  = t.join();
  t.aim(branch, then);
  t.aim(jump, end);
  auto builder = t.module("lib:branches");
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
  const auto published = publishTemplate(f, builder, "lib:branches");

  for (const bool taken : {true, false}) {
    SCOPED_TRACE(taken ? "taken" : "fall through");
    Engine compiler;
    const CellRef cond   = compiler.arena.makeScalarCell(taken);
    const CellRef value  = compiler.arena.makeScalarCell(std::int64_t{41});
    const CellRef result = compiler.arena.makeCell();
    const std::array operands{cond, value};
    const std::array results{result};
    const auto expanded =
        expandTemplate(*f.context, published.symbol, compiler.core,
                       {.operands = operands, .results = results});
    ASSERT_TRUE(expanded) << expanded.error().message;

    // The Branch and the Jump name instructions of the clone, not the
    // template's.
    const auto &spin = compiler.core.dims().spin;
    std::vector<CellRef> chain{expanded->first};
    while (const auto next =
               compiler.arena.linked(chain.back(), spin, DimVector::POS))
      chain.push_back(*next);
    ASSERT_EQ(chain.size(), 5U);
    EXPECT_EQ(compiler.core.inputsOf(chain[0])[1], chain[3]);
    EXPECT_EQ(compiler.core.inputsOf(chain[2])[0], chain[4]);
    EXPECT_EQ(chain.back(), expanded->last);

    Caller caller{compiler};
    caller.splice(*expanded);
    const auto ran = caller.run();
    EXPECT_TRUE(ran.success) << ran.errorMessage;
    EXPECT_EQ(compiler.arena.asInt64(result),
              std::optional<std::int64_t>{taken ? 42 : 41});
  }
}

TEST(ModuleTemplateExpansionTest, AnExpansionIsRefusedByNameAndWritesNothing) {
  AbiFixture f;
  enable(f);
  TemplateBuilder t{f};
  addBody(t);
  auto builder = t.module("lib:refused");
  ASSERT_TRUE(exportTemplate(builder, templateRoutine(2)));
  const auto published = publishTemplate(f, builder, "lib:refused");

  Engine compiler;
  const CellRef x   = compiler.arena.makeScalarCell(std::int64_t{1});
  const CellRef out = compiler.arena.makeCell();
  const auto before = compiler.arena.cellCount();
  const std::array one{x};
  const std::array both{x, x};
  const std::array res{out};
  const std::array none = std::array<CellRef, 0>{};
  const auto arity = expandTemplate(*f.context, published.symbol, compiler.core,
                                    {.operands = one, .results = res});
  ASSERT_FALSE(arity);
  EXPECT_EQ(arity.error().kind, FaultKind::Refused);
  EXPECT_EQ(refusalOf(arity.error()), RefusalReason::ArityMismatch);
  const auto results =
      expandTemplate(*f.context, published.symbol, compiler.core,
                     {.operands = both, .results = none});
  ASSERT_FALSE(results);
  EXPECT_EQ(refusalOf(results.error()), RefusalReason::ArityMismatch);

  const std::array foreign{x, ArenaManifold::refOf(1'000'000)};
  const auto wrong = expandTemplate(*f.context, published.symbol, compiler.core,
                                    {.operands = foreign, .results = res});
  ASSERT_FALSE(wrong);
  EXPECT_EQ(wrong.error().kind, FaultKind::Refused);
  EXPECT_EQ(refusalOf(wrong.error()), RefusalReason::WrongValueClass);
  EXPECT_EQ(compiler.arena.cellCount(), before);

  // A released handle is InvalidHandle, and the template is untouched.
  ASSERT_TRUE(f.context->release(published.symbol));
  const auto gone = expandTemplate(*f.context, published.symbol, compiler.core,
                                   {.operands = both, .results = res});
  ASSERT_FALSE(gone);
  EXPECT_EQ(gone.error().kind, FaultKind::InvalidHandle);
}

TEST(ModuleTemplateExpansionTest, AnExportThatIsNotATemplateIsUnsupported) {
  AbiFixture f;
  enable(f);
  // A wing routine: `Add k k -> out`, then a Halt.
  const CellRef value = f.arena.makeScalarCell(std::int64_t{2});
  const CellRef out   = f.arena.makeCell();
  const CellRef add   = f.vm.mintOpcode(OpcodeKind::Add, "#ADD");
  f.core.bindInput(add, value);
  f.core.bindInput(add, value);
  f.core.bindOutput(add, out);
  const CellRef halt = f.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
  ASSERT_TRUE(f.arena.link(add, f.core.dims().spin, DimVector::POS, halt));
  auto builder = ModuleBuilder::create(f.core, "lib:wing", "1.0");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(add);
  ASSERT_TRUE(def);
  ASSERT_TRUE(builder->addOp(add));
  ASSERT_TRUE(builder->addOp(halt));
  ASSERT_TRUE(builder->addExport(
      {.key        = std::string("t"),
       .kind       = SymbolKind::Routine,
       .definition = *def,
       .routine =
           RoutineDescriptor{.convention = CallConvention::WingRoutine}}));
  const auto published = publishTemplate(f, *builder, "lib:wing");

  Engine compiler;
  const std::array<CellRef, 0> none{};
  const auto refused =
      expandTemplate(*f.context, published.symbol, compiler.core,
                     {.operands = none, .results = none});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  EXPECT_THAT(refused.error().message, HasSubstr("not an InlineTemplate"));
}

} // namespace
} // namespace module_test
