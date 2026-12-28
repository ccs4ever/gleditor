/**
 * @file module_call_test.cpp
 * @brief The module ABI's callable and closure ABI: derived descriptors,
 *        frame, closure and fragment trampolines, GraphEntry runs, logic
 *        queries, View exports and the static verify checks
 *        (vortex-module-abi.md §7.6, §9.1, §9.3-§9.5, §6.4, §16.1 "Calls",
 *        "Outcomes").
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "vortex_frame_test_access.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;

struct Calls : AbiFixture {
  using AbiFixture::AbiFixture;

  CellRef op(const OpcodeKind kind, const std::vector<CellRef> &inputs,
             const std::vector<CellRef> &outputs = {}) {
    const CellRef made = vm.mintOpcode(kind, "#TEST");
    for (const CellRef input : inputs) core.bindInput(made, input);
    for (const CellRef output : outputs) core.bindOutput(made, output);
    ops.push_back(made);
    return made;
  }
  void spin(const CellRef from, const CellRef to) {
    EXPECT_TRUE(arena.link(from, core.dims().spin, DimVector::POS, to));
  }

  /// A frame whose body @p body builds from its reserved descriptor; the
  /// body returns its entry op.
  CellRef frame(const std::vector<CellRef> &locals,
                const std::vector<FramePort> &arguments,
                const std::vector<FramePort> &results,
                const std::function<CellRef(CellRef)> &body) {
    const auto reserved = vm.reserveFrameDescriptor();
    EXPECT_TRUE(reserved);
    const CellRef entry = body(*reserved);
    const auto done =
        vm.finalizeFrameDescriptor(*reserved, {.entry         = entry,
                                               .locals        = locals,
                                               .argumentPorts = arguments,
                                               .resultPorts   = results});
    EXPECT_TRUE(done) << done.error().message;
    return *reserved;
  }

  /// `Add a a -> r; ReturnFrame`: twice its Cell argument.
  CellRef doubler() {
    const CellRef a = arena.makeCell();
    const CellRef r = arena.makeCell();
    return frame({a, r}, {{a, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
                 [&](const CellRef self) {
                   const CellRef add = op(OpcodeKind::Add, {a, a}, {r});
                   spin(add, op(OpcodeKind::ReturnFrame, {self}));
                   return add;
                 });
  }

  /// `StreamAppend a -> r; ReturnFrame`: its Stream argument as its Stream
  /// result.
  CellRef echo() {
    const CellRef a = arena.makeCell();
    const CellRef r = arena.makeCell();
    return frame({a, r}, {{a, FramePortKind::Stream}},
                 {{r, FramePortKind::Stream}}, [&](const CellRef self) {
                   const CellRef append =
                       op(OpcodeKind::StreamAppend, {a}, {r});
                   spin(append, op(OpcodeKind::ReturnFrame, {self}));
                   return append;
                 });
  }

  struct Built {
    ModuleSetHandle set;
    InstanceHandle instance;
    ModuleId id;
  };

  /// Finishes, publishes and instantiates the module @p add fills.
  Built module(const std::string &path,
               const std::function<void(ModuleBuilder &)> &add) {
    auto b = ModuleBuilder::create(core, path, "1");
    EXPECT_TRUE(b) << b.error().message;
    add(*b);
    for (const CellRef made : ops) EXPECT_TRUE(b->addOp(made));
    ops.clear();
    auto made = b->finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    auto done       = context->publish(std::nullopt, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    auto inst = context->instantiate(done->set, *info->id, {});
    EXPECT_TRUE(inst) << inst.error().message;
    return {done->set, *inst, *info->id};
  }

  /// One export over one definition.
  std::function<void(ModuleBuilder &)> one(const std::string &name,
                                           const SymbolKind kind,
                                           const CellRef entry,
                                           const bool frameSignature = true) {
    return [=](ModuleBuilder &b) {
      const auto def = b.addDefinition(entry);
      EXPECT_TRUE(def);
      EXPECT_TRUE(b.addExport({.key            = name,
                               .kind           = kind,
                               .definition     = *def,
                               .routine        = {},
                               .frameSignature = frameSignature}));
    };
  }

  Result<CallableHandle> bound(const Built &m, const std::string &path,
                               const ExportKey &key) {
    auto symbol = context->resolve(m.set, path, key);
    if (!symbol) return std::unexpected(symbol.error());
    return context->bind(*symbol, m.instance);
  }

  Invocation call(CallScope &scope, const CallableHandle callee,
                  const std::vector<Value> &positional,
                  const std::vector<NamedArg> &named = {},
                  const std::stop_token stop         = {}) {
    return context->invoke(scope, {.callee       = callee,
                                   .positional   = positional,
                                   .named        = named,
                                   .budget       = {},
                                   .cancellation = stop});
  }

  /// The Int64 a Reference result or item names.
  std::optional<std::int64_t> intOf(const OwnedValue &value) {
    const Value &v = value.view();
    if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
    const auto *ref = std::get_if<Reference>(&v);
    if (ref == nullptr) return std::nullopt;
    auto read = context->read(ref->target);
    if (!read) return std::nullopt;
    if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    return std::nullopt;
  }

  std::vector<std::int64_t> drain(const StreamHandle stream) {
    std::vector<std::int64_t> out;
    for (;;) {
      const auto pulled = context->pull(stream, {});
      const auto *item  = std::get_if<Item>(&pulled.outcome);
      if (item == nullptr) {
        EXPECT_TRUE(std::holds_alternative<End>(pulled.outcome));
        break;
      }
      out.push_back(intOf(item->values.at(0)).value_or(-1));
    }
    return out;
  }

  Fault failure(const Invocation &done) {
    const auto *failed = std::get_if<Failed>(&done.outcome);
    if (failed == nullptr) {
      ADD_FAILURE() << "the call did not fail";
      return {};
    }
    return failed->fault;
  }

  std::vector<CellRef> ops;
};

TEST(ModuleCallTest, AFrameRoutineDerivesItsDescriptorAndReturns) {
  Calls f;
  const CellRef d = f.doubler();
  const auto m = f.module("lib:frame", f.one("twice", SymbolKind::Routine, d));
  const auto info = f.context->describe(m.set, {m.id, ExportKey{"twice"}});
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_TRUE(info->routine);
  EXPECT_EQ(info->routine->convention, CallConvention::FrameRoutine);
  ASSERT_EQ(info->routine->parameters.size(), 1U);
  EXPECT_EQ(info->routine->parameters[0].cls, ParamClass::Cell);
  EXPECT_EQ(info->routine->parameters[0].presence, Presence::Required);
  ASSERT_EQ(info->routine->results.size(), 1U);
  EXPECT_EQ(info->routine->namedActuals, NamedActuals::Refuse);

  const auto callee = f.bound(m, "lib:frame", ExportKey{"twice"});
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done     = f.call(*scope, *callee, {std::int64_t{21}});
  const auto *results = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(results, nullptr) << f.failure(done).message;
  ASSERT_EQ(results->values.size(), 1U);
  EXPECT_EQ(f.intOf(results->values[0]), 42);
}

TEST(ModuleCallTest, ArityPresenceAndValueClassRefuseBeforeAnyEffect) {
  Calls f;
  const CellRef d = f.doubler();
  const auto m = f.module("lib:frame", f.one("twice", SymbolKind::Routine, d));
  const auto callee = f.bound(m, "lib:frame", ExportKey{"twice"});
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto cells    = f.arena.cellCount();
  const auto reasonOf = [&](const Invocation &done) {
    return refusalOf(f.failure(done));
  };
  EXPECT_EQ(reasonOf(f.call(*scope, *callee, {})),
            RefusalReason::ArityMismatch);
  EXPECT_EQ(
      reasonOf(f.call(*scope, *callee, {std::int64_t{1}, std::int64_t{2}})),
      RefusalReason::ArityMismatch);
  EXPECT_EQ(reasonOf(f.call(*scope, *callee, {Absent{}})),
            RefusalReason::PresenceMismatch);
  EXPECT_EQ(
      reasonOf(f.call(*scope, *callee, {}, {{"x", Value{std::int64_t{1}}}})),
      RefusalReason::NamedActualRefused);
  EXPECT_EQ(f.arena.cellCount(), cells) << "a refusal writes nothing";
}

TEST(ModuleCallTest, AStreamResultFrameIsAGeneratorThatYieldsItsResult) {
  Calls f;
  const CellRef e = f.echo();
  const auto m = f.module("lib:echo", f.one("echo", SymbolKind::Generator, e));
  const auto callee = f.bound(m, "lib:echo", ExportKey{"echo"});
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done     = f.call(*scope, *callee, {std::int64_t{3}});
  const auto *yielded = std::get_if<Yielded>(&done.outcome);
  ASSERT_NE(yielded, nullptr) << f.failure(done).message;
  EXPECT_EQ(f.drain(yielded->stream), std::vector<std::int64_t>{3});
  // End repeats, and close succeeds once.
  EXPECT_TRUE(std::holds_alternative<End>(
      f.context->pull(yielded->stream, {}).outcome));
  EXPECT_TRUE(f.context->close(yielded->stream, CloseMode::Commit));
  EXPECT_FALSE(f.context->close(yielded->stream, CloseMode::Commit));
  // A StreamHandle actual refuses: a nested stream is a second LIFO entry.
  const auto again = f.call(*scope, *callee, {std::int64_t{1}});
  const auto *open = std::get_if<Yielded>(&again.outcome);
  ASSERT_NE(open, nullptr);
  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  EXPECT_EQ(refusalOf(f.failure(f.call(*inner, *callee, {open->stream}))),
            RefusalReason::WrongValueClass);
}

TEST(ModuleCallTest, AStreamFormalTakesAListOnlyThatEndsInStructuralNil) {
  Calls f;
  auto vlog       = f.core.vlog();
  const CellRef e = f.echo();
  const auto m = f.module("lib:echo", f.one("echo", SymbolKind::Generator, e));
  const auto callee = f.bound(m, "lib:echo", ExportKey{"echo"});
  ASSERT_TRUE(callee) << callee.error().message;
  const auto num = [&](const std::int64_t n) {
    return f.arena.makeScalarCell(n);
  };
  const auto cons = [&](const CellRef h, const CellRef t) {
    return vlog.makeTerm(".", std::vector<CellRef>{h, t});
  };
  const auto run = [&](const CellRef list) {
    auto scope = f.context->beginScope({});
    EXPECT_TRUE(scope);
    const auto handle = adopt(*f.context, list);
    EXPECT_TRUE(handle);
    const auto done = f.call(*scope, *callee, {Value{Reference{*handle}}});
    std::optional<std::vector<std::int64_t>> items;
    if (const auto *yielded = std::get_if<Yielded>(&done.outcome)) {
      items = f.drain(yielded->stream);
      EXPECT_TRUE(f.context->close(yielded->stream, CloseMode::Commit));
    }
    EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
    return items;
  };
  EXPECT_EQ(run(cons(num(1), cons(num(2), vlog.makeNil()))),
            (std::vector<std::int64_t>{1, 2}));
  EXPECT_EQ(run(vlog.makeNil()), std::vector<std::int64_t>{});
  // Only the initial value may stand for itself: a list that ends in anything
  // but structural nil is no list, so `.(1, X)` is not the values 1, X.
  EXPECT_FALSE(run(cons(num(1), vlog.makeVar())));
  EXPECT_FALSE(run(cons(num(1), num(2))));
  EXPECT_FALSE(run(cons(num(1), cons(num(2), f.arena.makeCell("[]")))));
}

TEST(ModuleCallTest, ARoutineWithAStreamResultIsRefusedAtFinish) {
  Calls f;
  const CellRef e = f.echo();
  auto b          = ModuleBuilder::create(f.core, "lib:bad", "1");
  ASSERT_TRUE(b);
  f.one("echo", SymbolKind::Routine, e)(*b);
  for (const CellRef made : f.ops) ASSERT_TRUE(b->addOp(made));
  const auto made = b->finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(made.error().kind, FaultKind::Malformed);
  EXPECT_EQ(refusalOf(made.error()), RefusalReason::MalformedDescriptor);
}

TEST(ModuleCallTest, AGroupsPortRefusesAHostCall) {
  Calls f;
  const CellRef g = f.arena.makeCell();
  const CellRef r = f.arena.makeCell();
  const CellRef d =
      f.frame({g, r}, {{g, FramePortKind::Groups}}, {{r, FramePortKind::Cell}},
              [&](const CellRef self) {
                return f.op(OpcodeKind::ReturnFrame, {self});
              });
  const auto m = f.module("lib:groups", f.one("rest", SymbolKind::Routine, d));
  const auto callee = f.bound(m, "lib:groups", ExportKey{"rest"});
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(refusalOf(f.failure(f.call(*scope, *callee, {std::int64_t{1}}))),
            RefusalReason::UnsupportedPort);
}

TEST(ModuleCallTest, AFrameThatFailsIsNoSolutionAndAStopIsCancelled) {
  Calls f;
  const CellRef a = f.arena.makeCell();
  const CellRef r = f.arena.makeCell();
  const CellRef d =
      f.frame({a, r}, {{a, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
              [&](const CellRef self) {
                // A frame body's last op is a ReturnFrame.
                const CellRef fail = f.op(OpcodeKind::Fail, {});
                f.spin(fail, f.op(OpcodeKind::ReturnFrame, {self}));
                return fail;
              });
  const CellRef ok = f.doubler();
  const auto m     = f.module("lib:fail", [&](ModuleBuilder &b) {
    f.one("never", SymbolKind::Routine, d)(b);
    f.one("twice", SymbolKind::Routine, ok)(b);
  });
  const auto never = f.bound(m, "lib:fail", ExportKey{"never"});
  const auto twice = f.bound(m, "lib:fail", ExportKey{"twice"});
  ASSERT_TRUE(never && twice);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto first = f.call(*scope, *twice, {std::int64_t{2}});
  ASSERT_TRUE(std::holds_alternative<Returned>(first.outcome));
  const auto noSolution = f.failure(f.call(*scope, *never, {std::int64_t{1}}));
  EXPECT_EQ(noSolution.kind, FaultKind::NoSolution) << noSolution.message;
  // The first call's result is still readable: a failing call leaves its
  // scope's earlier calls intact.
  EXPECT_EQ(f.intOf(std::get<Returned>(first.outcome).values[0]), 4);
  std::stop_source stop;
  stop.request_stop();
  EXPECT_TRUE(std::holds_alternative<Cancelled>(
      f.call(*scope, *twice, {std::int64_t{2}}, {}, stop.get_token()).outcome));
  EXPECT_TRUE(scope->end(ScopeEnd::Commit));
}

/// A closure over `StreamAppend c a -> r`: its capture, then its argument.
struct ClosureCode {
  CellRef descriptor;
};
ClosureCode appendClosure(Calls &f) {
  const CellRef c     = f.arena.makeCell();
  const CellRef a     = f.arena.makeCell();
  const CellRef r     = f.arena.makeCell();
  const CellRef frame = f.frame(
      {c, a, r}, {{c, FramePortKind::Stream}, {a, FramePortKind::Stream}},
      {{r, FramePortKind::Stream}}, [&](const CellRef self) {
        const CellRef append = f.op(OpcodeKind::StreamAppend, {c, a}, {r});
        f.spin(append, f.op(OpcodeKind::ReturnFrame, {self}));
        return append;
      });
  const auto closure = f.vm.makeClosureDescriptor(
      {.frameDescriptor     = frame,
       .captureStreamCount  = 1,
       .minFormalCount      = 1,
       .maxFormalCount      = 1,
       .frameInputs         = {{ClosureInputSource::Capture, 0},
                               {ClosureInputSource::Applied, 0}},
       .variadicFormalIndex = {},
       .formalNames         = std::vector<std::optional<std::string>>{"x"}});
  EXPECT_TRUE(closure) << closure.error().message;
  return {*closure};
}

TEST(ModuleCallTest, CreateCallableCapturesAndTheCallYields) {
  Calls f;
  const auto code = appendClosure(f);
  const auto m =
      f.module("lib:lambda",
               f.one("plus", SymbolKind::ClosureTemplate, code.descriptor));
  const auto info = f.context->describe(m.set, {m.id, ExportKey{"plus"}});
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_TRUE(info->routine);
  EXPECT_EQ(info->routine->captures.size(), 1U);
  ASSERT_EQ(info->routine->parameters.size(), 1U);
  EXPECT_EQ(info->routine->parameters[0].name, "x");
  EXPECT_EQ(info->routine->namedActuals, NamedActuals::Accept);

  auto symbol = f.context->resolve(m.set, "lib:lambda", ExportKey{"plus"});
  ASSERT_TRUE(symbol);
  // A closure template is called through createCallable, never bound.
  const auto bindFails = f.context->bind(*symbol, m.instance);
  ASSERT_FALSE(bindFails);
  EXPECT_EQ(bindFails.error().kind, FaultKind::Unsupported);

  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto wrong = f.context->createCallable(*scope, *symbol, m.instance, {});
  ASSERT_FALSE(wrong);
  EXPECT_EQ(refusalOf(wrong.error()), RefusalReason::ArityMismatch);
  const std::array<Value, 1> captures{std::int64_t{7}};
  const auto callable =
      f.context->createCallable(*scope, *symbol, m.instance, captures);
  ASSERT_TRUE(callable) << callable.error().message;
  const auto done     = f.call(*scope, *callable, {std::int64_t{1}});
  const auto *yielded = std::get_if<Yielded>(&done.outcome);
  ASSERT_NE(yielded, nullptr) << f.failure(done).message;
  EXPECT_EQ(f.drain(yielded->stream), (std::vector<std::int64_t>{7, 1}));
  ASSERT_TRUE(f.context->close(yielded->stream, CloseMode::Abandon));
  // Named actuals reach the same formal.
  const auto named =
      f.call(*scope, *callable, {}, {{"x", Value{std::int64_t{5}}}});
  const auto *byName = std::get_if<Yielded>(&named.outcome);
  ASSERT_NE(byName, nullptr) << f.failure(named).message;
  EXPECT_EQ(f.drain(byName->stream), (std::vector<std::int64_t>{7, 5}));
  ASSERT_TRUE(f.context->close(byName->stream, CloseMode::Commit));
  EXPECT_TRUE(scope->end(ScopeEnd::Commit));
  // The callable ended with its scope.
  auto later = f.context->beginScope({});
  ASSERT_TRUE(later);
  EXPECT_EQ(f.failure(f.call(*later, *callable, {std::int64_t{1}})).kind,
            FaultKind::Stale);
}

TEST(ModuleCallTest, SeventyThousandCreateCallablesEachInItsOwnScopeSucceed) {
  Calls f;
  const auto code = appendClosure(f);
  const auto m =
      f.module("lib:lambda",
               f.one("plus", SymbolKind::ClosureTemplate, code.descriptor));
  auto symbol = f.context->resolve(m.set, "lib:lambda", ExportKey{"plus"});
  ASSERT_TRUE(symbol);
  const std::array<Value, 1> captures{std::int64_t{1}};
  for (int i = 0; i < 70'000; ++i) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto made =
        f.context->createCallable(*scope, *symbol, m.instance, captures);
    ASSERT_TRUE(made) << i << ": " << made.error().message;
    ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  }
}

TEST(ModuleCallTest, APresenceFlagIsNoFormalAndIsSetExactlyWhenSupplied) {
  Calls f;
  // Ports: the formal's Stream, then its presence flag, which is also the
  // result, so the call reports what the runtime bound it to.
  const CellRef a = f.arena.makeCell();
  const CellRef p = f.arena.makeCell();
  const CellRef frame =
      f.frame({a, p}, {{a, FramePortKind::Stream}, {p, FramePortKind::Cell}},
              {{p, FramePortKind::Cell}}, [&](const CellRef self) {
                return f.op(OpcodeKind::ReturnFrame, {self});
              });
  const auto closure = f.vm.makeClosureDescriptor(
      {.frameDescriptor     = frame,
       .captureStreamCount  = 0,
       .minFormalCount      = 0,
       .maxFormalCount      = 1,
       .frameInputs         = {{ClosureInputSource::Applied, 0},
                               {ClosureInputSource::AppliedPresence, 0}},
       .variadicFormalIndex = {},
       .formalNames         = {}});
  ASSERT_TRUE(closure) << closure.error().message;
  const auto m =
      f.module("lib:opt", f.one("given", SymbolKind::Routine, *closure));
  const auto info = f.context->describe(m.set, {m.id, ExportKey{"given"}});
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_EQ(info->routine->parameters.size(), 1U) << "the flag is no formal";
  EXPECT_EQ(info->routine->parameters[0].presence, Presence::Optional);
  const auto callee = f.bound(m, "lib:opt", ExportKey{"given"});
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto flag = [&](const std::vector<Value> &args) -> std::optional<bool> {
    const auto done      = f.call(*scope, *callee, args);
    const auto *returned = std::get_if<Returned>(&done.outcome);
    if (returned == nullptr) {
      ADD_FAILURE() << f.failure(done).message;
      return std::nullopt;
    }
    const auto *ref = std::get_if<Reference>(&returned->values.at(0).view());
    if (ref == nullptr) return std::nullopt;
    auto read = f.context->read(ref->target);
    if (!read) return std::nullopt;
    const auto *b = std::get_if<bool>(&read->view());
    if (b == nullptr) return std::nullopt;
    return *b;
  };
  EXPECT_EQ(flag({std::int64_t{1}}), true);
  EXPECT_EQ(flag({}), false);
  EXPECT_EQ(flag({Absent{}}), false) << "Absent to an Optional is no actual";
}

TEST(ModuleCallTest, AFragmentRunsThroughRunCallAndReturnsItsResult) {
  Calls f;
  const DimRef entryDim = f.core.findOrMintDimension("d.entry");
  const auto &dims      = f.core.dims();
  const CellRef head    = f.arena.makeCell();
  const CellRef body    = f.op(OpcodeKind::Return, {});
  ASSERT_TRUE(f.arena.link(head, entryDim, DimVector::POS, body));
  const CellRef descriptor = f.arena.makeCell();
  ASSERT_TRUE(f.arena.link(head, dims.values, DimVector::POS, descriptor));
  const auto field = [&](const DimRef dim, const CellRef value) {
    const CellRef record = f.arena.makeCell();
    EXPECT_TRUE(f.arena.link(record, dims.values, DimVector::POS, value));
    EXPECT_TRUE(f.arena.link(descriptor, dim, DimVector::POS, record));
  };
  field(dims.fragmentResult, f.arena.makeScalarCell(std::int64_t{42}));
  field(dims.fragmentProduced, f.arena.makeScalarCell(true));
  const CellRef param = f.arena.makeCell();
  ASSERT_TRUE(f.arena.link(param, dims.name, DimVector::POS,
                           f.arena.makeCell(std::string_view{"x"})));
  ASSERT_TRUE(f.arena.link(descriptor, dims.grab, DimVector::POS, param));
  const auto m =
      f.module("lib:frag", f.one("answer", SymbolKind::Fragment, head, false));
  const auto info = f.context->describe(m.set, {m.id, ExportKey{"answer"}});
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_TRUE(info->routine);
  EXPECT_EQ(info->routine->convention, CallConvention::Fragment);
  ASSERT_EQ(info->routine->parameters.size(), 1U);
  EXPECT_EQ(info->routine->parameters[0].name, "x");
  const auto callee = f.bound(m, "lib:frag", ExportKey{"answer"});
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(refusalOf(f.failure(f.call(*scope, *callee, {}))),
            RefusalReason::ArityMismatch);
  const auto done      = f.call(*scope, *callee, {std::int64_t{1}});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr) << f.failure(done).message;
  EXPECT_EQ(f.intOf(returned->values.at(0)), 42);
}

TEST(ModuleCallTest, RunOfAGraphEntryYieldsItsOutputsInOrder) {
  Calls f;
  const CellRef s      = f.arena.makeCell();
  const CellRef empty  = f.arena.makeCell();
  const CellRef one    = f.arena.makeScalarCell(std::int64_t{1});
  const CellRef two    = f.arena.makeScalarCell(std::int64_t{2});
  const CellRef clear  = f.op(OpcodeKind::StreamClear, {}, {s});
  const CellRef append = f.op(OpcodeKind::StreamAppend, {one, two}, {s});
  const CellRef none   = f.op(OpcodeKind::StreamClear, {}, {empty});
  const CellRef halt   = f.op(OpcodeKind::Halt, {});
  f.spin(clear, append);
  f.spin(append, none);
  f.spin(none, halt);
  const CellRef nothing = f.op(OpcodeKind::StreamClear, {}, {empty});
  f.spin(nothing, f.op(OpcodeKind::Halt, {}));
  const auto m = f.module("lib:graph", [&](ModuleBuilder &b) {
    const auto entry = b.addDefinition(clear);
    const auto out   = b.addDefinition(s);
    const auto gap   = b.addDefinition(empty);
    const auto bare  = b.addDefinition(nothing);
    ASSERT_TRUE(entry && out && gap && bare);
    ASSERT_TRUE(b.addExport({.key        = "main",
                             .kind       = SymbolKind::GraphEntry,
                             .definition = *entry,
                             .outputs    = {*out, *gap}}));
    ASSERT_TRUE(b.addExport({.key        = "none",
                             .kind       = SymbolKind::GraphEntry,
                             .definition = *bare,
                             .outputs    = {*gap}}));
  });
  auto main    = f.context->resolve(m.set, "lib:graph", ExportKey{"main"});
  auto bare    = f.context->resolve(m.set, "lib:graph", ExportKey{"none"});
  ASSERT_TRUE(main && bare);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto run      = f.context->run(*scope, {.entry        = *main,
                                                .instance     = m.instance,
                                                .budget       = {},
                                                .cancellation = {}});
  const auto *yielded = std::get_if<Yielded>(&run.outcome);
  ASSERT_NE(yielded, nullptr) << f.failure(run).message;
  // While the run's stream is open, another call of the image refuses.
  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  const auto blocked = f.context->run(*inner, {.entry        = *bare,
                                               .instance     = m.instance,
                                               .budget       = {},
                                               .cancellation = {}});
  EXPECT_EQ(refusalOf(f.failure(blocked)), RefusalReason::ActivationOpen);
  ASSERT_TRUE(inner->end(ScopeEnd::Rollback));
  EXPECT_EQ(f.drain(yielded->stream), (std::vector<std::int64_t>{1, 2}));
  ASSERT_TRUE(f.context->close(yielded->stream, CloseMode::Commit));
  const auto empties         = f.context->run(*scope, {.entry        = *bare,
                                                       .instance     = m.instance,
                                                       .budget       = {},
                                                       .cancellation = {}});
  const auto *nothingYielded = std::get_if<Yielded>(&empties.outcome);
  ASSERT_NE(nothingYielded, nullptr) << f.failure(empties).message;
  EXPECT_TRUE(std::holds_alternative<End>(
      f.context->pull(nothingYielded->stream, {}).outcome));
  ASSERT_TRUE(f.context->close(nothingYielded->stream, CloseMode::Abandon));
}

/// list/1 as three facts, list([]), list([1]) and list([1,2]). A clause with
/// variables cannot be a module's cell yet: a Vlog variable sits on the core's
/// one d.vars rank, which the closure walk follows out of the module (§6.4;
/// deferred to OAF-17, whose Vprolog packages need it).
CellRef listFacts(Calls &f) {
  auto vlog       = f.core.vlog();
  const auto nil  = [&] { return f.arena.makeCell(std::string_view{"[]"}); };
  const auto cons = [&](const CellRef h, const CellRef t) {
    return vlog.makeTerm(".", std::vector<CellRef>{h, t});
  };
  const auto num = [&](const std::int64_t n) {
    return f.arena.makeScalarCell(n);
  };
  const CellRef predicate = f.arena.makeCell(std::string_view{"list"});
  for (const CellRef list :
       {nil(), cons(num(1), nil()), cons(num(1), cons(num(2), nil()))})
    f.stdlib.addClause(predicate,
                       vlog.makeTerm("list", std::vector<CellRef>{list}));
  return predicate;
}

TEST(ModuleCallTest, AQueryYieldsOneItemPerSolutionAndRendersListAnswers) {
  Calls f;
  const CellRef facts = listFacts(f);
  const PredicateKey key{"list", 1};
  const auto m = f.module("lib:list", [&](ModuleBuilder &b) {
    const auto def = b.addDefinition(facts);
    ASSERT_TRUE(def);
    ASSERT_TRUE(b.addExport({.key        = key,
                             .kind       = SymbolKind::PredicateSet,
                             .definition = *def,
                             .logic      = LogicDescriptor{}}));
  });
  auto missing = f.context->resolve(m.set, "lib:list", PredicateKey{"nope", 1});
  ASSERT_FALSE(missing);
  EXPECT_EQ(missing.error().kind, FaultKind::MissingSymbol);
  auto predicate = f.context->resolve(m.set, "lib:list", key);
  ASSERT_TRUE(predicate) << predicate.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const std::array<QueryArgument, 2> tooMany{Unbound{}, Unbound{}};
  const auto refusedQuery = f.context->query(*scope, {.predicate = *predicate,
                                                      .instance  = m.instance,
                                                      .arguments = tooMany,
                                                      .budget    = {},
                                                      .cancellation = {}});
  ASSERT_FALSE(refusedQuery);
  EXPECT_EQ(refusalOf(refusedQuery.error()), RefusalReason::ArityMismatch);

  const std::array<QueryArgument, 1> args{Unbound{}};
  const auto cycles = f.vm.totalCycles();
  const auto stream = f.context->query(*scope, {.predicate    = *predicate,
                                                .instance     = m.instance,
                                                .arguments    = args,
                                                .budget       = {},
                                                .cancellation = {}});
  ASSERT_TRUE(stream) << stream.error().message;
  EXPECT_EQ(f.vm.totalCycles(), cycles) << "query runs nothing";
  std::vector<std::string> xs;
  for (;;) {
    const auto pulled = f.context->pull(*stream, {});
    const auto *item  = std::get_if<Item>(&pulled.outcome);
    if (item == nullptr) {
      EXPECT_TRUE(std::holds_alternative<End>(pulled.outcome))
          << std::get<Failed>(pulled.outcome).fault.message;
      break;
    }
    ASSERT_EQ(item->values.size(), 1U);
    const auto x = std::get<Reference>(item->values[0].view()).target;
    auto text    = f.context->renderTerm(x);
    ASSERT_TRUE(text) << text.error().message;
    xs.push_back(*text);
    if (*text == "[1]") {
      const auto read = f.context->read(x);
      ASSERT_FALSE(read);
      EXPECT_EQ(refusalOf(read.error()), RefusalReason::WrongValueClass);
    }
  }
  EXPECT_EQ(xs, (std::vector<std::string>{"[]", "[1]", "[1, 2]"}));
  ASSERT_TRUE(f.context->close(*stream, CloseMode::Abandon));

  // No solution is End, never an empty success.
  auto nine = f.context->makeScalar(*scope, std::int64_t{9});
  ASSERT_TRUE(nine);
  const std::array<QueryArgument, 1> none{Value{Reference{*nine}}};
  const auto empty = f.context->query(*scope, {.predicate    = *predicate,
                                               .instance     = m.instance,
                                               .arguments    = none,
                                               .budget       = {},
                                               .cancellation = {}});
  ASSERT_TRUE(empty) << empty.error().message;
  EXPECT_TRUE(std::holds_alternative<End>(f.context->pull(*empty, {}).outcome));
  ASSERT_TRUE(f.context->close(*empty, CloseMode::Abandon));
}

TEST(ModuleCallTest, AViewExportNeedsItsValidatorAndReadsAsACopy) {
  Calls f;
  const CellRef root  = f.arena.makeCell(std::string_view{"axes"});
  const CellRef child = f.arena.makeCell(std::string_view{"x"});
  ASSERT_TRUE(f.arena.link(root, f.core.dims().step, DimVector::POS, child));
  const CellRef payload = f.arena.makeCell(std::string_view{"view"});
  const auto m          = f.module("lib:view", [&](ModuleBuilder &b) {
    const auto def = b.addDefinition(root);
    ASSERT_TRUE(def);
    ASSERT_TRUE(b.addExport({.key        = "main",
                                      .kind       = SymbolKind::View,
                                      .definition = *def,
                                      .payloads   = {{.namespaceId = "vpl.view",
                                                      .version     = 1,
                                                      .required    = false,
                                                      .root        = payload,
                                                      .opaque      = {}}}}));
  });
  auto symbol = f.context->resolve(m.set, "lib:view", ExportKey{"main"});
  ASSERT_TRUE(symbol);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto refusal = f.context->readExport(*scope, *symbol, m.instance);
  ASSERT_FALSE(refusal);
  EXPECT_EQ(refusal.error().kind, FaultKind::Unsupported);
  f.runtime->registerPayloadSchema("vpl.view", 1);
  const auto read = f.context->readExport(*scope, *symbol, m.instance);
  ASSERT_TRUE(read) << read.error().message;
  const auto *view = std::get_if<ViewHandle>(&read->view());
  ASSERT_NE(view, nullptr);
  const auto copy = viewOf(*f.context, *view);
  ASSERT_TRUE(copy) << copy.error().message;
  EXPECT_NE(*copy, root) << "a copy, never an alias into the module";
  EXPECT_EQ(f.arena.textOf(*copy), "axes");
  ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  EXPECT_FALSE(viewOf(*f.context, *view)) << "the view ends with its scope";
}

TEST(ModuleCallTest, VerifyRefusesAFrameThatWritesOutsideItsLocals) {
  Calls f;
  const CellRef global = f.arena.makeCell();
  const CellRef a      = f.arena.makeCell();
  const CellRef d =
      f.frame({a}, {{a, FramePortKind::Cell}}, {}, [&](const CellRef self) {
        const CellRef add = f.op(OpcodeKind::Add, {a, a}, {global});
        f.spin(add, f.op(OpcodeKind::ReturnFrame, {self}));
        return add;
      });
  auto b = ModuleBuilder::create(f.core, "lib:writes", "1");
  ASSERT_TRUE(b);
  f.one("write", SymbolKind::Routine, d)(*b);
  const auto g = b->addDefinition(global);
  ASSERT_TRUE(g);
  for (const CellRef made : f.ops) ASSERT_TRUE(b->addOp(made));
  const auto made = b->finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(made.error().kind, FaultKind::Malformed);
  EXPECT_EQ(refusalOf(made.error()), RefusalReason::WritesPublishedCode);
  EXPECT_NE(made.error().message.find("write"), std::string::npos)
      << made.error().message;
}

TEST(ModuleCallTest, VerifyRefusesALinkedInAFrame) {
  Calls f;
  const CellRef a = f.arena.makeCell();
  const CellRef r = f.arena.makeCell();
  const CellRef d =
      f.frame({a, r}, {{a, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
              [&](const CellRef self) {
                const CellRef linked =
                    f.op(OpcodeKind::Linked,
                         {a, f.core.dims().step,
                          f.arena.makeScalarCell(std::int64_t{1}),
                          f.arena.makeScalarCell(false)},
                         {r});
                f.spin(linked, f.op(OpcodeKind::ReturnFrame, {self}));
                return linked;
              });
  auto b = ModuleBuilder::create(f.core, "lib:linked", "1");
  ASSERT_TRUE(b);
  f.one("peek", SymbolKind::Routine, d)(*b);
  for (const CellRef made : f.ops) ASSERT_TRUE(b->addOp(made));
  const auto made = b->finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(refusalOf(made.error()), RefusalReason::WritesPublishedCode);
}

TEST(ModuleCallTest, AWingGeneratorWhoseEntryReachesAReturnIsMalformed) {
  Calls f;
  const CellRef out    = f.arena.makeCell();
  const CellRef halt   = f.op(OpcodeKind::Halt, {});
  const CellRef choice = f.op(OpcodeKind::Choice, {halt});
  f.spin(choice, f.op(OpcodeKind::Return, {}));
  auto b = ModuleBuilder::create(f.core, "lib:proc", "1");
  ASSERT_TRUE(b);
  const auto entry = b->addDefinition(choice);
  const auto h     = b->addDefinition(halt);
  const auto o     = b->addDefinition(out);
  ASSERT_TRUE(entry && h && o);
  for (const CellRef made : f.ops) ASSERT_TRUE(b->addOp(made));
  ASSERT_TRUE(
      b->addExport({.key        = "each",
                    .kind       = SymbolKind::Generator,
                    .definition = *entry,
                    .routine    = RoutineDescriptor{
                           .convention = CallConvention::WingRoutine,
                           .yield = YieldPoint{.haltOp = *h, .outCell = *o}}}));
  const auto made = b->finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(refusalOf(made.error()), RefusalReason::MalformedDescriptor);
}

TEST(ModuleCallTest, AWingRoutineWithNoSignatureDerivesItsWings) {
  Calls f;
  const CellRef in  = f.arena.makeScalarCell(std::int64_t{0});
  const CellRef out = f.arena.makeCell();
  const CellRef add = f.op(OpcodeKind::Add, {in, in}, {out});
  f.spin(add, f.op(OpcodeKind::Halt, {}));
  const auto m =
      f.module("lib:wing", f.one("twice", SymbolKind::Routine, add, false));
  const auto info = f.context->describe(m.set, {m.id, ExportKey{"twice"}});
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_TRUE(info->routine);
  EXPECT_EQ(info->routine->convention, CallConvention::WingRoutine);
  EXPECT_EQ(info->routine->parameters.size(), 2U);
  EXPECT_EQ(info->routine->results.size(), 1U);
  const auto callee = f.bound(m, "lib:wing", ExportKey{"twice"});
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done = f.call(*scope, *callee, {std::int64_t{4}, std::int64_t{4}});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr) << f.failure(done).message;
  EXPECT_EQ(f.intOf(returned->values.at(0)), 8);
}

TEST(ModuleCallTest, AThousandStreamResultCallsLeaveNoTrampolineKey) {
  Calls f;
  const CellRef e = f.echo();
  const auto m = f.module("lib:echo", f.one("echo", SymbolKind::Generator, e));
  const auto callee = f.bound(m, "lib:echo", ExportKey{"echo"});
  ASSERT_TRUE(callee);
  const auto once = [&] {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto done     = f.call(*scope, *callee, {std::int64_t{1}});
    const auto *yielded = std::get_if<Yielded>(&done.outcome);
    ASSERT_NE(yielded, nullptr) << f.failure(done).message;
    ASSERT_TRUE(f.context->close(yielded->stream, CloseMode::Commit));
    ASSERT_TRUE(scope->end(ScopeEnd::Commit));
  };
  once();
  // Every cell-keyed table the frame tests read is as the first call left
  // it: the call end forgot the trampoline's cells (§7.14). The scalar
  // section holds counters that only grow.
  const auto tables = [&] {
    auto sections = FrameTestAccess::sections(f.vm);
    std::erase_if(sections, [](const auto &section) {
      return section.first == "scalars";
    });
    return sections;
  };
  const auto before = tables();
  const auto refs   = f.vm.snapshotBindings().cellReferences.size();
  for (int i = 0; i < 1'000; ++i) once();
  EXPECT_EQ(tables(), before);
  EXPECT_EQ(f.vm.snapshotBindings().cellReferences.size(), refs);
}

TEST(ModuleCallTest, AFrameCallOverItsCellBudgetIsABudgetFault) {
  Calls f;
  const CellRef d = f.doubler();
  const auto m = f.module("lib:frame", f.one("twice", SymbolKind::Routine, d));
  const auto callee = f.bound(m, "lib:frame", ExportKey{"twice"});
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const std::array<Value, 1> args{std::int64_t{1}};
  const auto done  = f.context->invoke(*scope, {.callee       = *callee,
                                                .positional   = args,
                                                .named        = {},
                                                .budget       = {.cells = 2},
                                                .cancellation = {}});
  const auto spent = f.failure(done);
  EXPECT_EQ(spent.kind, FaultKind::Budget) << spent.message;
  EXPECT_EQ(budgetDimensionOf(spent), BudgetDimension::Cells);
  EXPECT_GT(done.usage.cells, 0U) << "usage is present on failure";
}

// -- Stream-port callees at depth (OAF-29, PR-24) ----------------------------

// A callee with Stream ports needs the VM's stream tables on its pooled
// cursor. The context makes that cursor the stream owner while the call runs
// and settles the owner to the innermost open stream after, so the call is
// legal one LIFO entry deeper, under a stream's choice points, and on any
// outcome leaves the tables as it found them (§7.5).

/// The cell-keyed tables the frame tests read, without the counters that only
/// grow.
std::vector<std::pair<std::string, std::string>> tableRows(const VortexVM &vm) {
  auto sections = FrameTestAccess::sections(vm);
  std::erase_if(sections,
                [](const auto &section) { return section.first == "scalars"; });
  return sections;
}

/// list/1 as a PredicateSet and `echo` as a Generator, published and bound.
struct ListAndEcho {
  explicit ListAndEcho(Calls &f)
      : lists(f.module("lib:list", [&, facts = listFacts(f)](ModuleBuilder &b) {
          const auto def = b.addDefinition(facts);
          EXPECT_TRUE(def);
          EXPECT_TRUE(b.addExport({.key        = key,
                                   .kind       = SymbolKind::PredicateSet,
                                   .definition = *def,
                                   .logic      = LogicDescriptor{}}));
        })) {}

  PredicateKey key{"list", 1};
  Calls::Built lists;
};

TEST(ModuleCallTest,
     AStreamCalleeUnderAQueryChoicePointLeavesTheQueryItsAnswers) {
  Calls f;
  const ListAndEcho facts(f);
  const CellRef e = f.echo();
  const auto echo =
      f.module("lib:echo", f.one("echo", SymbolKind::Generator, e));
  const auto callee = f.bound(echo, "lib:echo", ExportKey{"echo"});
  ASSERT_TRUE(callee) << callee.error().message;
  auto predicate = f.context->resolve(facts.lists.set, "lib:list", facts.key);
  ASSERT_TRUE(predicate) << predicate.error().message;

  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const std::array<QueryArgument, 1> args{Unbound{}};
  const auto stream =
      f.context->query(*scope, {.predicate    = *predicate,
                                .instance     = facts.lists.instance,
                                .arguments    = args,
                                .budget       = {},
                                .cancellation = {}});
  ASSERT_TRUE(stream) << stream.error().message;
  std::vector<std::string> answers;
  std::vector<std::int64_t> echoed;
  for (std::int64_t n = 1;; ++n) {
    const auto pulled = f.context->pull(*stream, {});
    const auto *item  = std::get_if<Item>(&pulled.outcome);
    if (item == nullptr) {
      EXPECT_TRUE(std::holds_alternative<End>(pulled.outcome));
      break;
    }
    const auto text = f.context->renderTerm(
        std::get<Reference>(item->values.at(0).view()).target);
    ASSERT_TRUE(text) << text.error().message;
    answers.push_back(*text);
    // The query left alternatives above its base: the choice points this
    // call runs under. The call's rollback must not disturb them.
    auto inner = f.context->beginScope({});
    ASSERT_TRUE(inner);
    const auto done     = f.call(*inner, *callee, {n});
    const auto *yielded = std::get_if<Yielded>(&done.outcome);
    ASSERT_NE(yielded, nullptr) << f.failure(done).message;
    for (const auto value : f.drain(yielded->stream)) echoed.push_back(value);
    ASSERT_TRUE(f.context->close(yielded->stream, CloseMode::Commit));
    ASSERT_TRUE(inner->end(ScopeEnd::Rollback));
  }
  EXPECT_EQ(answers, (std::vector<std::string>{"[]", "[1]", "[1, 2]"}));
  EXPECT_EQ(echoed, (std::vector<std::int64_t>{1, 2, 3}));
  ASSERT_TRUE(f.context->close(*stream, CloseMode::Abandon));
  EXPECT_FALSE(f.vm.streamOwner());
}

TEST(ModuleCallTest, AFaultOrACancelAtDepthLeavesTheStreamTablesClean) {
  Calls f;
  const ListAndEcho facts(f);
  const CellRef e = f.echo();
  const CellRef a = f.arena.makeCell();
  const CellRef r = f.arena.makeCell();
  const CellRef bad =
      f.frame({a, r}, {{a, FramePortKind::Stream}},
              {{r, FramePortKind::Stream}}, [&](const CellRef self) {
                const CellRef fail = f.op(OpcodeKind::Fail, {});
                f.spin(fail, f.op(OpcodeKind::ReturnFrame, {self}));
                return fail;
              });
  const auto echo  = f.module("lib:echo", [&](ModuleBuilder &b) {
    f.one("echo", SymbolKind::Generator, e)(b);
    f.one("never", SymbolKind::Generator, bad)(b);
  });
  const auto good  = f.bound(echo, "lib:echo", ExportKey{"echo"});
  const auto never = f.bound(echo, "lib:echo", ExportKey{"never"});
  ASSERT_TRUE(good && never);
  auto predicate = f.context->resolve(facts.lists.set, "lib:list", facts.key);
  ASSERT_TRUE(predicate) << predicate.error().message;

  const auto atRest = tableRows(f.vm);
  auto scope        = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const std::array<QueryArgument, 1> args{Unbound{}};
  const auto stream =
      f.context->query(*scope, {.predicate    = *predicate,
                                .instance     = facts.lists.instance,
                                .arguments    = args,
                                .budget       = {},
                                .cancellation = {}});
  ASSERT_TRUE(stream) << stream.error().message;
  ASSERT_TRUE(
      std::holds_alternative<Item>(f.context->pull(*stream, {}).outcome));

  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  const auto before      = tableRows(f.vm);
  const auto owner       = f.vm.streamOwner();
  const auto expectClean = [&](const char *what) {
    EXPECT_EQ(tableRows(f.vm), before) << what;
    EXPECT_EQ(f.vm.streamOwner(), owner) << what;
  };

  const auto noSolution = f.failure(f.call(*inner, *never, {std::int64_t{1}}));
  EXPECT_EQ(noSolution.kind, FaultKind::NoSolution) << noSolution.message;
  expectClean("a failed call");

  std::stop_source stop;
  stop.request_stop();
  EXPECT_TRUE(std::holds_alternative<Cancelled>(
      f.call(*inner, *good, {std::int64_t{1}}, {}, stop.get_token()).outcome));
  expectClean("a cancelled call");

  const std::array<Value, 1> one{std::int64_t{1}};
  const auto spent =
      f.failure(f.context->invoke(*inner, {.callee       = *good,
                                           .positional   = one,
                                           .named        = {},
                                           .budget       = {.cells = 2},
                                           .cancellation = {}}));
  EXPECT_EQ(spent.kind, FaultKind::Budget) << spent.message;
  expectClean("a call over its cell budget");

  // The scope still takes a call after the three failures.
  const auto again    = f.call(*inner, *good, {std::int64_t{7}});
  const auto *yielded = std::get_if<Yielded>(&again.outcome);
  ASSERT_NE(yielded, nullptr) << f.failure(again).message;
  EXPECT_EQ(f.drain(yielded->stream), std::vector<std::int64_t>{7});
  ASSERT_TRUE(f.context->close(yielded->stream, CloseMode::Abandon));
  expectClean("a call after the failures");

  ASSERT_TRUE(inner->end(ScopeEnd::Rollback));
  // The query resumes across the nested scope, and everything unwinds.
  EXPECT_TRUE(
      std::holds_alternative<Item>(f.context->pull(*stream, {}).outcome));
  ASSERT_TRUE(f.context->close(*stream, CloseMode::Abandon));
  ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  EXPECT_EQ(tableRows(f.vm), atRest);
  EXPECT_FALSE(f.vm.streamOwner());
}

TEST(ModuleCallTest, TenThousandNestedStreamCallsLeaveTheTablesAndCellsFlat) {
  Calls f;
  const CellRef e = f.echo();
  const auto m = f.module("lib:echo", f.one("echo", SymbolKind::Generator, e));
  const auto callee = f.bound(m, "lib:echo", ExportKey{"echo"});
  ASSERT_TRUE(callee);
  // An outer stream stays open across an inner scope's call, so the inner
  // call runs one entry deeper, under the outer stream's choice points.
  const auto once = [&] {
    auto outer = f.context->beginScope({});
    ASSERT_TRUE(outer);
    const auto first   = f.call(*outer, *callee, {std::int64_t{1}});
    const auto *opened = std::get_if<Yielded>(&first.outcome);
    ASSERT_NE(opened, nullptr) << f.failure(first).message;
    {
      auto inner = f.context->beginScope({});
      ASSERT_TRUE(inner);
      const auto second  = f.call(*inner, *callee, {std::int64_t{2}});
      const auto *nested = std::get_if<Yielded>(&second.outcome);
      ASSERT_NE(nested, nullptr) << f.failure(second).message;
      ASSERT_EQ(f.drain(nested->stream), std::vector<std::int64_t>{2});
      ASSERT_TRUE(f.context->close(nested->stream, CloseMode::Commit));
      ASSERT_TRUE(inner->end(ScopeEnd::Rollback));
    }
    ASSERT_EQ(f.drain(opened->stream), std::vector<std::int64_t>{1});
    ASSERT_TRUE(f.context->close(opened->stream, CloseMode::Commit));
    // A commit would keep each call's trampoline cells, so rollback is what
    // shows the nested calls leak none.
    ASSERT_TRUE(outer->end(ScopeEnd::Rollback));
  };
  once();
  const auto before = tableRows(f.vm);
  const auto refs   = f.vm.snapshotBindings().cellReferences.size();
  const auto cells  = f.arena.cellCount();
  for (int i = 0; i < 10'000; ++i) {
    once();
    if (::testing::Test::HasFatalFailure()) return;
  }
  EXPECT_EQ(tableRows(f.vm), before);
  EXPECT_EQ(f.vm.snapshotBindings().cellReferences.size(), refs);
  EXPECT_EQ(f.arena.cellCount(), cells);
  EXPECT_FALSE(f.vm.streamOwner());
}

} // namespace
} // namespace zigzag::vortex::abi
