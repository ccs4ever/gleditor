/**
 * @file module_linked_call_test.cpp
 * @brief ext.linked-calls (vortex-module-abi-extensions.md §9, OAF-23): one
 *        module calling another's export through LinkedCall. The call site
 *        names a binding row of the caller's manifest, so it is part of the
 *        caller's identity; the link resolves only to the exact module the
 *        dependency record names while that module is still current at its
 *        path and no trusted revocation names it.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/module_sandbox.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;
using testing::HasSubstr;
using xanadu::identity::StandardCryptoEngine;

struct Links : AbiFixture {
  explicit Links(const bool enable = true) {
    if (enable) runtime->enableExtension(std::string{kLinkedCallsExtension});
    runtime->enableExtension(std::string{kLazyExtension});
  }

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

  /// `Mul a k -> r; ReturnFrame`: its Cell argument times @p factor.
  CellRef times(const std::int64_t factor) {
    const CellRef a     = arena.makeCell();
    const CellRef r     = arena.makeCell();
    const CellRef k     = arena.makeScalarCell(factor);
    const auto reserved = vm.reserveFrameDescriptor();
    EXPECT_TRUE(reserved);
    const CellRef mul = op(OpcodeKind::Mul, {a, k}, {r});
    spin(mul, op(OpcodeKind::ReturnFrame, {*reserved}));
    const auto done = vm.finalizeFrameDescriptor(
        *reserved, {.entry         = mul,
                    .locals        = {a, r},
                    .argumentPorts = {{a, FramePortKind::Cell}},
                    .resultPorts   = {{r, FramePortKind::Cell}}});
    EXPECT_TRUE(done) << done.error().message;
    return *reserved;
  }

  struct Built {
    ModuleSetHandle set;
    std::optional<InstanceHandle> instance;
    ModuleId id;
  };

  /// Finishes and publishes the module @p add fills; instantiates it unless
  /// @p instantiate is false. A refusal at publish is returned as the fault.
  Result<Built> module(const std::string &path,
                       const std::function<void(ModuleBuilder &)> &add,
                       const bool replace     = false,
                       const bool instantiate = true) {
    auto b = ModuleBuilder::create(core, path, "1");
    if (!b) return std::unexpected(b.error());
    add(*b);
    for (const CellRef made : ops) EXPECT_TRUE(b->addOp(made));
    ops.clear();
    auto made = b->finish(*context, {});
    if (!made) return std::unexpected(made.error());
    const auto info = context->inspect(*made);
    if (!info) return std::unexpected(info.error());
    std::optional<ModuleSetHandle> base;
    if (replace) {
      auto current = context->moduleSet();
      if (!current) return std::unexpected(current.error());
      base = *current;
    }
    auto done = context->publish(base, std::array{*made},
                                 {.replaceExistingPath = replace});
    if (!done) return std::unexpected(done.error());
    Built out{.set = done->set, .instance = std::nullopt, .id = *info->id};
    if (instantiate) {
      auto inst = context->instantiate(done->set, *info->id, {});
      if (!inst) return std::unexpected(inst.error());
      out.instance = *inst;
    }
    return out;
  }

  /// lib:dep (or @p path) exporting `scale`, its argument times @p factor.
  Built callee(const std::int64_t factor, const std::string &path = "lib:dep",
               const bool replace = false) {
    const CellRef entry = times(factor);
    auto built          = module(
        path,
        [&](ModuleBuilder &b) {
          const auto def = b.addDefinition(entry);
          ASSERT_TRUE(def);
          ASSERT_TRUE(b.addExport({.key            = "scale",
                                            .kind           = SymbolKind::Routine,
                                            .definition     = *def,
                                            .routine        = {},
                                            .frameSignature = true}));
        },
        replace);
    EXPECT_TRUE(built) << built.error().message;
    return *built;
  }

  /// The caller's GraphEntry `main`: `LinkedCall scale(x) -> r`, then r as
  /// the one item of its output stream.
  std::function<void(ModuleBuilder &)> callerOf(const ModuleId &dep,
                                                const std::int64_t x) {
    const CellRef site = arena.makeCell();
    const CellRef r    = arena.makeCell();
    const CellRef s    = arena.makeCell();
    const CellRef linked =
        op(OpcodeKind::LinkedCall, {site, arena.makeScalarCell(x)}, {r});
    const CellRef clear  = op(OpcodeKind::StreamClear, {}, {s});
    const CellRef append = op(OpcodeKind::StreamAppend, {r}, {s});
    spin(linked, clear);
    spin(clear, append);
    spin(append, op(OpcodeKind::Halt, {}));
    return [=](ModuleBuilder &b) {
      const std::array bindings{
          ImportBinding{.remote = ExportKey{"scale"}, .localAlias = {}}};
      ASSERT_TRUE(b.addDependency(dep, bindings));
      ASSERT_TRUE(b.addLinkSite(site, dep, ExportKey{"scale"}));
      const auto entry = b.addDefinition(linked);
      const auto out   = b.addDefinition(s);
      ASSERT_TRUE(entry && out);
      ASSERT_TRUE(b.addExport({.key        = "main",
                               .kind       = SymbolKind::GraphEntry,
                               .definition = *entry,
                               .outputs    = {*out}}));
    };
  }

  /// A frame routine of the ops from @p entry, whose ReturnFrame @p ret takes
  /// the descriptor.
  CellRef frameOf(const CellRef entry, const CellRef ret,
                  const std::vector<CellRef> &locals,
                  const std::vector<FramePort> &in, const CellRef out) {
    const auto made =
        vm.makeFrameDescriptor({.entry         = entry,
                                .locals        = locals,
                                .argumentPorts = in,
                                .resultPorts   = {{out, FramePortKind::Cell}}});
    EXPECT_TRUE(made) << made.error().message;
    core.bindInput(ret, *made);
    return *made;
  }

  /// Module @p path exporting `later`, which answers a lazy 42 and takes no
  /// notice of its argument, and `force`, which answers its argument's value.
  Built lazyModule(const std::string &path, const std::int64_t version,
                   const bool replace = false) {
    const CellRef product = arena.makeCell();
    const CellRef mul     = op(OpcodeKind::Mul,
                               {arena.makeScalarCell(std::int64_t{42} * version),
                                arena.makeScalarCell(std::int64_t{1})},
                               {product});
    const CellRef bodyRet = op(OpcodeKind::ReturnFrame, {});
    spin(mul, bodyRet);
    const auto body = vm.makeClosureDescriptor(
        {.frameDescriptor    = frameOf(mul, bodyRet, {product}, {}, product),
         .captureStreamCount = 0,
         .maxFormalCount     = 0});
    EXPECT_TRUE(body);
    const CellRef unused  = arena.makeCell();
    const CellRef handle  = arena.makeCell();
    const CellRef lazy    = arena.makeCell();
    const CellRef create  = op(OpcodeKind::CreateClosure, {*body}, {handle});
    const CellRef delay   = op(OpcodeKind::Delay, {handle}, {lazy});
    const CellRef lazyRet = op(OpcodeKind::ReturnFrame, {});
    spin(create, delay);
    spin(delay, lazyRet);
    const CellRef later = frameOf(create, lazyRet, {unused, handle, lazy},
                                  {{unused, FramePortKind::Cell}}, lazy);
    const CellRef a     = arena.makeCell();
    const CellRef r     = arena.makeCell();
    const CellRef force =
        op(OpcodeKind::Force, {a, arena.makeScalarCell(std::int64_t{0})}, {r});
    const CellRef forceRet = op(OpcodeKind::ReturnFrame, {});
    spin(force, forceRet);
    const CellRef forcing =
        frameOf(force, forceRet, {a, r}, {{a, FramePortKind::Cell}}, r);
    auto built = module(
        path,
        [&](ModuleBuilder &b) {
          ASSERT_TRUE(b.addExtension(std::string{kLazyExtension}, true));
          for (const auto &[name, entry] :
               {std::pair{"later", later}, std::pair{"force", forcing}}) {
            const auto def = b.addDefinition(entry);
            ASSERT_TRUE(def);
            ASSERT_TRUE(b.addExport({.key            = name,
                                     .kind           = SymbolKind::Routine,
                                     .definition     = *def,
                                     .routine        = {},
                                     .frameSignature = true}));
          }
        },
        replace);
    EXPECT_TRUE(built) << built.error().message;
    return *built;
  }

  /// Module @p path whose GraphEntry `main` gives one lazy 42. A graph runs
  /// from its instance's image, so the lazy value's code is there and not in
  /// the published cells.
  Built lazyGraph(const std::string &path) {
    const CellRef product = arena.makeCell();
    const CellRef mul     = op(OpcodeKind::Mul,
                               {arena.makeScalarCell(std::int64_t{42}),
                                arena.makeScalarCell(std::int64_t{1})},
                               {product});
    const CellRef bodyRet = op(OpcodeKind::ReturnFrame, {});
    spin(mul, bodyRet);
    const auto body = vm.makeClosureDescriptor(
        {.frameDescriptor    = frameOf(mul, bodyRet, {product}, {}, product),
         .captureStreamCount = 0,
         .maxFormalCount     = 0});
    EXPECT_TRUE(body);
    const CellRef handle = arena.makeCell();
    const CellRef lazy   = arena.makeCell();
    const CellRef s      = arena.makeCell();
    const CellRef clear  = op(OpcodeKind::StreamClear, {}, {s});
    const CellRef create = op(OpcodeKind::CreateClosure, {*body}, {handle});
    const CellRef delay  = op(OpcodeKind::Delay, {handle}, {lazy});
    const CellRef append = op(OpcodeKind::StreamAppend, {lazy}, {s});
    spin(clear, create);
    spin(create, delay);
    spin(delay, append);
    spin(append, op(OpcodeKind::Halt, {}));
    auto built = module(path, [&](ModuleBuilder &b) {
      ASSERT_TRUE(b.addExtension(std::string{kLazyExtension}, true));
      const auto entry = b.addDefinition(clear);
      const auto out   = b.addDefinition(s);
      ASSERT_TRUE(entry && out);
      ASSERT_TRUE(b.addExport({.key        = "main",
                               .kind       = SymbolKind::GraphEntry,
                               .definition = *entry,
                               .outputs    = {*out}}));
    });
    EXPECT_TRUE(built) << built.error().message;
    return *built;
  }

  /// Runs `main` of @p maker and hands its one item to `force` of @p taker:
  /// the value, or the fault. @p before runs between the two.
  Result<std::int64_t> forceItem(
      const Built &maker, const std::string &path, const Built &taker,
      const std::function<void()> &before = [] {}) {
    auto main  = context->resolve(maker.set, path, ExportKey{"main"});
    auto scope = context->beginScope({});
    if (!main || !scope) throw std::runtime_error("no main to run");
    const auto done     = context->run(*scope, {.entry        = *main,
                                                .instance     = *maker.instance,
                                                .budget       = {},
                                                .cancellation = {}});
    const auto *yielded = std::get_if<Yielded>(&done.outcome);
    if (yielded == nullptr) throw std::runtime_error("main gave no stream");
    const auto pulled = context->pull(yielded->stream, {});
    const auto *item  = std::get_if<Item>(&pulled.outcome);
    if (item == nullptr) throw std::runtime_error("main gave no item");
    before();
    Result<std::int64_t> out = -1;
    {
      auto inner = context->beginScope({});
      if (!inner) throw std::runtime_error(inner.error().message);
      const auto value =
          call(*inner, taker, "lib:taker", "force", item->values.at(0).view());
      if (value)
        out = intOf(*value).value_or(-1);
      else
        out = std::unexpected(value.error());
      EXPECT_TRUE(inner->end(ScopeEnd::Rollback));
    }
    EXPECT_TRUE(context->close(yielded->stream, CloseMode::Abandon));
    std::ignore = scope->end(ScopeEnd::Rollback);
    return out;
  }

  /// Calls @p name of @p m in @p scope with @p arg: its one value, or the
  /// fault.
  Result<OwnedValue> call(CallScope &scope, const Built &m,
                          const std::string &path, const std::string &name,
                          const Value &arg) {
    auto symbol = context->resolve(m.set, path, ExportKey{name});
    if (!symbol) return std::unexpected(symbol.error());
    auto callee = context->bind(*symbol, *m.instance);
    if (!callee) return std::unexpected(callee.error());
    auto done = context->invoke(scope, {.callee       = *callee,
                                        .positional   = std::array{arg},
                                        .named        = {},
                                        .budget       = {},
                                        .cancellation = {}});
    if (auto *failed = std::get_if<Failed>(&done.outcome))
      return std::unexpected(std::move(failed->fault));
    auto *returned = std::get_if<Returned>(&done.outcome);
    if (returned == nullptr || returned->values.size() != 1)
      return std::unexpected(Fault{.kind    = FaultKind::Internal,
                                   .detail  = {},
                                   .message = "not one value"});
    return std::move(returned->values.front());
  }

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

  /// Runs `main` of @p caller: its items, or the fault it failed with.
  Result<std::vector<std::int64_t>> run(const Built &caller,
                                        const std::string &path) {
    auto set = context->moduleSet();
    if (!set) return std::unexpected(set.error());
    auto main = context->resolve(*set, path, ExportKey{"main"});
    if (!main) return std::unexpected(main.error());
    auto scope = context->beginScope({});
    if (!scope) return std::unexpected(scope.error());
    const auto done = context->run(*scope, {.entry        = *main,
                                            .instance     = *caller.instance,
                                            .budget       = {},
                                            .cancellation = {}});
    if (const auto *failed = std::get_if<Failed>(&done.outcome)) {
      std::ignore = scope->end(ScopeEnd::Rollback);
      return std::unexpected(failed->fault);
    }
    const auto *yielded = std::get_if<Yielded>(&done.outcome);
    EXPECT_NE(yielded, nullptr);
    std::vector<std::int64_t> out;
    for (;;) {
      const auto pulled = context->pull(yielded->stream, {});
      const auto *item  = std::get_if<Item>(&pulled.outcome);
      if (item == nullptr) break;
      out.push_back(intOf(item->values.at(0)).value_or(-1));
    }
    EXPECT_TRUE(context->close(yielded->stream, CloseMode::Commit));
    std::ignore = scope->end(ScopeEnd::Commit);
    return out;
  }

  std::vector<CellRef> ops;
};

[[nodiscard]] const LinkDetail *linkDetail(const Fault &fault) {
  return std::get_if<LinkDetail>(&fault.detail);
}

[[nodiscard]] ModuleRevocation
revoke(const StandardCryptoEngine &signer, const ModuleId &id,
       const ModuleRevocationReason reason,
       const std::optional<ModuleId> next = std::nullopt,
       const std::uint64_t sequence       = 1) {
  auto signedRecord = signRevocation(signer, {.id           = id,
                                              .reason       = reason,
                                              .supersededBy = next,
                                              .sequence     = sequence,
                                              .signer       = {},
                                              .signature    = {}});
  EXPECT_TRUE(signedRecord) << signedRecord.error().message;
  return *signedRecord;
}

[[nodiscard]] StandardCryptoEngine signer() {
  auto made = StandardCryptoEngine::generate();
  EXPECT_TRUE(made);
  return std::move(*made);
}

// -- the row -----------------------------------------------------------------

TEST(ModuleLinkedCallTest, TheRowIsAppendedUnderItsExtension) {
  const auto &row = opcodeInfo(OpcodeKind::LinkedCall);
  EXPECT_EQ(static_cast<std::size_t>(OpcodeKind::LinkedCall), 113U);
  EXPECT_EQ(row.extension, kLinkedCallsExtension);
  EXPECT_EQ(row.family, Family::Frame);
  EXPECT_FALSE(row.meshRunnable);
  ASSERT_TRUE(row.meshRefusal);
  EXPECT_EQ(std::string{*row.meshRefusal},
            "a linked call needs a module registry");
}

TEST(ModuleLinkedCallTest, TheHandBackRowIsAppendedUnderItsExtension) {
  const auto &row = opcodeInfo(OpcodeKind::LinkedCallEach);
  EXPECT_EQ(static_cast<std::size_t>(OpcodeKind::LinkedCallEach), 114U);
  EXPECT_EQ(row.extension, kLinkedCallsExtension);
  EXPECT_EQ(row.family, Family::Frame);
  EXPECT_FALSE(row.meshRunnable);
  ASSERT_TRUE(row.meshRefusal);
  EXPECT_EQ(std::string{*row.meshRefusal},
            "a linked call needs a module registry");
}

TEST(ModuleLinkedCallTest, TheMeshRefusesALinkedCallByItsRowsText) {
  const auto &row = opcodeInfo(OpcodeKind::LinkedCall);
  const mesh::VortexProgram program{
      .cells        = {{}, {}, {}, {}},
      .instructions = {{0, OpcodeKind::LinkedCall, {2}, {3}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{3, false}}};
  const auto sealed = mesh::sealVortexProgram(program);
  ASSERT_FALSE(sealed);
  EXPECT_EQ(sealed.error(), std::string{*row.meshRefusal});
}

// -- calls ------------------------------------------------------------------

TEST(ModuleLinkedCallTest, ACallerRunsAnotherModulesExport) {
  Links f;
  const auto dep    = f.callee(3);
  const auto caller = f.module("lib:caller", f.callerOf(dep.id, 14));
  ASSERT_TRUE(caller) << caller.error().message;
  const auto items = f.run(*caller, "lib:caller");
  ASSERT_TRUE(items) << items.error().message;
  EXPECT_EQ(*items, (std::vector<std::int64_t>{42}));
  // A second run uses the cached link and answers the same.
  const auto again = f.run(*caller, "lib:caller");
  ASSERT_TRUE(again) << again.error().message;
  EXPECT_EQ(*again, (std::vector<std::int64_t>{42}));
}

TEST(ModuleLinkedCallTest, TheCallSiteIsPartOfTheCallersIdentity) {
  Links f;
  const auto three = f.callee(3, "lib:three");
  const auto five  = f.callee(5, "lib:five");
  const auto first = f.module("lib:caller.a", f.callerOf(three.id, 2));
  const auto other = f.module("lib:caller.a", f.callerOf(five.id, 2), true);
  ASSERT_TRUE(first && other);
  // One caller, one argument, one export name: only the dependency differs.
  EXPECT_NE(first->id, other->id);
  const auto cell =
      findModuleById(f.core, *findModuleDimensions(f.core), other->id);
  ASSERT_TRUE(cell);
  const auto sites = linkSitesOf(f.core, *findModuleDimensions(f.core), *cell);
  ASSERT_EQ(sites.size(), 1U);
  const auto site =
      readLinkSite(f.core, *findModuleDimensions(f.core), sites.front());
  ASSERT_TRUE(site) << site.error().message;
  EXPECT_EQ(site->target, five.id);
  EXPECT_EQ(site->callerPath, "lib:caller.a");
  EXPECT_EQ(site->key, ExportKey{"scale"});
}

TEST(ModuleLinkedCallTest, ALinkSiteNeedsADeclaredBinding) {
  Links f;
  auto b = ModuleBuilder::create(f.core, "lib:lonely", "1");
  ASSERT_TRUE(b);
  const ModuleId nobody{};
  const auto refused =
      b->addLinkSite(f.arena.makeCell(), nobody, ExportKey{"scale"});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
  EXPECT_THAT(refused.error().message, HasSubstr("without a dependency"));
}

TEST(ModuleLinkedCallTest, AModuleWithALinkedCallNeedsTheExtension) {
  Links f(false);
  const auto dep    = f.callee(3);
  const auto caller = f.module("lib:caller", f.callerOf(dep.id, 1));
  ASSERT_FALSE(caller);
  EXPECT_EQ(caller.error().kind, FaultKind::Unsupported);
  EXPECT_THAT(caller.error().message, HasSubstr("ext.linked-calls"));
}

// -- the version rule -------------------------------------------------------

TEST(ModuleLinkedCallTest, ALinkToAModuleNoLongerCurrentIsUnresolved) {
  Links f;
  const auto v1     = f.callee(3);
  const auto caller = f.module("lib:caller", f.callerOf(v1.id, 14));
  ASSERT_TRUE(caller) << caller.error().message;
  ASSERT_TRUE(f.run(*caller, "lib:caller"));
  // v2 at the same path, published beside v1 (the caller keeps v1 live).
  const auto v2 = f.callee(4);
  ASSERT_NE(v1.id, v2.id);
  const auto refused = f.run(*caller, "lib:caller");
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unresolved);
  const auto *detail = linkDetail(refused.error());
  ASSERT_NE(detail, nullptr) << refused.error().message;
  EXPECT_EQ(detail->target, v1.id);
  EXPECT_EQ(detail->why, LinkRefusal::Superseded);
  EXPECT_EQ(detail->current, v2.id);
  EXPECT_THAT(refused.error().message,
              HasSubstr("lib:caller links lib:dep " + v1.id.hex() +
                        ": superseded by " + v2.id.hex()));
}

TEST(ModuleLinkedCallTest, PublishingACallerOfASupersededModuleIsRefused) {
  Links f;
  const auto v1 = f.callee(3);
  const auto v2 = f.callee(4);
  ASSERT_NE(v1.id, v2.id);
  const auto refused = f.module("lib:caller", f.callerOf(v1.id, 1));
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unresolved);
  const auto *detail = linkDetail(refused.error());
  ASSERT_NE(detail, nullptr) << refused.error().message;
  EXPECT_EQ(detail->current, v2.id);
  // Linked to the current one, it publishes and runs.
  const auto current = f.module("lib:caller", f.callerOf(v2.id, 10));
  ASSERT_TRUE(current) << current.error().message;
  const auto items = f.run(*current, "lib:caller");
  ASSERT_TRUE(items) << items.error().message;
  EXPECT_EQ(*items, (std::vector<std::int64_t>{40}));
}

// -- revocation -------------------------------------------------------------

TEST(ModuleLinkedCallTest, ARevokedModuleRefusesTheNextCall) {
  Links f;
  const auto key = signer();
  auto list = std::make_shared<RevocationList>(std::vector{key.publicKey()});
  f.runtime->setRevocations(list);
  const auto dep    = f.callee(3);
  const auto caller = f.module("lib:caller", f.callerOf(dep.id, 14));
  ASSERT_TRUE(caller) << caller.error().message;
  ASSERT_TRUE(f.run(*caller, "lib:caller"));
  ASSERT_TRUE(
      list->add(revoke(key, dep.id, ModuleRevocationReason::Vulnerable)));
  const auto refused = f.run(*caller, "lib:caller");
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unresolved);
  const auto *detail = linkDetail(refused.error());
  ASSERT_NE(detail, nullptr) << refused.error().message;
  EXPECT_EQ(detail->why, LinkRefusal::Revoked);
  EXPECT_EQ(detail->reason, ModuleRevocationReason::Vulnerable);
  EXPECT_THAT(refused.error().message, HasSubstr("revoked (vulnerable)"));
}

TEST(ModuleLinkedCallTest, ARevokedModuleCannotBeLinkedAtPublish) {
  Links f;
  const auto key = signer();
  auto list = std::make_shared<RevocationList>(std::vector{key.publicKey()});
  f.runtime->setRevocations(list);
  const auto dep = f.callee(3);
  ASSERT_TRUE(
      list->add(revoke(key, dep.id, ModuleRevocationReason::Malicious)));
  const auto refused = f.module("lib:caller", f.callerOf(dep.id, 1));
  ASSERT_FALSE(refused);
  const auto *detail = linkDetail(refused.error());
  ASSERT_NE(detail, nullptr) << refused.error().message;
  EXPECT_EQ(detail->reason, ModuleRevocationReason::Malicious);
}

// -- lazy values handed over by another module (ext.lazy) --------------------

TEST(ModuleLinkedCallTest, AnotherModulesLazyValueRunsItsCode) {
  Links f;
  const auto maker = f.lazyModule("lib:maker", 1);
  const auto taker = f.lazyModule("lib:taker", 2);
  auto scope       = f.context->beginScope({});
  const auto handed =
      f.call(*scope, maker, "lib:maker", "later", Value{std::int64_t{0}});
  ASSERT_TRUE(handed) << handed.error().message;
  const auto value =
      f.call(*scope, taker, "lib:taker", "force", handed->view());
  ASSERT_TRUE(value) << value.error().message;
  EXPECT_EQ(f.intOf(*value), 42);
  EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
}

TEST(ModuleLinkedCallTest, ALazyValueOfAModuleRevokedSinceIsUnresolved) {
  Links f;
  const auto key = signer();
  auto list = std::make_shared<RevocationList>(std::vector{key.publicKey()});
  f.runtime->setRevocations(list);
  const auto maker = f.lazyModule("lib:maker", 1);
  const auto taker = f.lazyModule("lib:taker", 2);
  auto scope       = f.context->beginScope({});
  const auto handed =
      f.call(*scope, maker, "lib:maker", "later", Value{std::int64_t{0}});
  const auto second =
      f.call(*scope, maker, "lib:maker", "later", Value{std::int64_t{0}});
  ASSERT_TRUE(handed && second);
  ASSERT_TRUE(f.call(*scope, taker, "lib:taker", "force", handed->view()));
  ASSERT_TRUE(
      list->add(revoke(key, maker.id, ModuleRevocationReason::Vulnerable)));
  const auto refused =
      f.call(*scope, taker, "lib:taker", "force", second->view());
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unresolved);
  const auto *detail = linkDetail(refused.error());
  ASSERT_NE(detail, nullptr) << refused.error().message;
  EXPECT_EQ(detail->why, LinkRefusal::Revoked);
  EXPECT_THAT(refused.error().message, HasSubstr("lib:maker"));
  // One it evaluated before is a value, and stays readable.
  const auto kept = f.call(*scope, taker, "lib:taker", "force", handed->view());
  ASSERT_TRUE(kept) << kept.error().message;
  EXPECT_EQ(f.intOf(*kept), 42);
  EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
}

TEST(ModuleLinkedCallTest, ASandboxedInstanceRunsNoLazyCodeItWasNotCheckedFor) {
  Links f;
  f.runtime->enableExtension(std::string{kSandboxExtension});
  const auto maker = f.lazyModule("lib:maker", 1);
  auto taker       = f.lazyModule("lib:taker", 2);
  auto confined    = f.context->instantiate(taker.set, taker.id,
                                            {.sandbox = SandboxProfile{}});
  ASSERT_TRUE(confined) << confined.error().message;
  taker.instance = *confined;
  auto scope     = f.context->beginScope({});
  const auto handed =
      f.call(*scope, maker, "lib:maker", "later", Value{std::int64_t{0}});
  const auto own =
      f.call(*scope, taker, "lib:taker", "later", Value{std::int64_t{0}});
  ASSERT_TRUE(handed && own);
  const auto refused =
      f.call(*scope, taker, "lib:taker", "force", handed->view());
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  EXPECT_THAT(refused.error().message, HasSubstr("sandbox"));
  const auto value = f.call(*scope, taker, "lib:taker", "force", own->view());
  ASSERT_TRUE(value) << value.error().message;
  EXPECT_EQ(f.intOf(*value), 84);
  EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
}

TEST(ModuleLinkedCallTest, LazyCodeInAnInstancesImageIsItsModules) {
  Links f;
  f.runtime->enableExtension(std::string{kSandboxExtension});
  const auto key = signer();
  auto list = std::make_shared<RevocationList>(std::vector{key.publicKey()});
  f.runtime->setRevocations(list);
  const auto maker = f.lazyGraph("lib:maker");
  auto taker       = f.lazyModule("lib:taker", 2);
  const auto value = f.forceItem(maker, "lib:maker", taker);
  ASSERT_TRUE(value) << value.error().message;
  EXPECT_EQ(*value, 42);

  // A sandboxed instance was not checked against that code.
  auto confined = f.context->instantiate(taker.set, taker.id,
                                         {.sandbox = SandboxProfile{}});
  ASSERT_TRUE(confined) << confined.error().message;
  auto inside          = taker;
  inside.instance      = *confined;
  const auto unchecked = f.forceItem(maker, "lib:maker", inside);
  ASSERT_FALSE(unchecked);
  EXPECT_EQ(unchecked.error().kind, FaultKind::Unsupported);
  EXPECT_THAT(unchecked.error().message, HasSubstr("sandbox"));

  // And a revocation reaches it.
  const auto revoked = f.forceItem(maker, "lib:maker", taker, [&] {
    ASSERT_TRUE(
        list->add(revoke(key, maker.id, ModuleRevocationReason::Vulnerable)));
  });
  ASSERT_FALSE(revoked);
  EXPECT_EQ(revoked.error().kind, FaultKind::Unresolved);
  EXPECT_THAT(revoked.error().message, HasSubstr("lib:maker"));
}

TEST(ModuleLinkedCallTest, LazyCodeKeepsItsModuleAfterItsInstanceIsUnloaded) {
  Links f;
  const auto key = signer();
  auto list = std::make_shared<RevocationList>(std::vector{key.publicKey()});
  f.runtime->setRevocations(list);
  const auto maker = f.lazyGraph("lib:maker");
  // What the run made stays in the arena, where a host may hold it.
  ASSERT_TRUE(f.run(maker, "lib:maker"));
  std::optional<CellRef> made;
  for (std::uint32_t dense = 0; dense < f.arena.cellCount(); ++dense)
    if (const auto lazy = f.vm.lazyCell(zigzag::ArenaManifold::refOf(dense));
        lazy && !lazy->done())
      made = lazy->cell;
  ASSERT_TRUE(made);
  ASSERT_TRUE(f.context->unload(*maker.instance));
  ASSERT_TRUE(
      list->add(revoke(key, maker.id, ModuleRevocationReason::Vulnerable)));
  const CellRef out = f.arena.makeCell();
  const CellRef force =
      f.op(OpcodeKind::Force, {*made, f.arena.makeScalarCell(std::int64_t{0})},
           {out});
  f.spin(force, f.op(OpcodeKind::Halt, {}));
  const auto done = f.vm.run(f.vm.spawnCursor(force, "host"), 1'000);
  EXPECT_FALSE(done.success);
  EXPECT_THAT(done.errorMessage, HasSubstr("revoked (vulnerable)"));
}

TEST(ModuleLinkedCallTest, TheSetTakesOnlyTrustedSignaturesAndOnlyGrows) {
  const auto trusted  = signer();
  const auto stranger = signer();
  RevocationList list({trusted.publicKey()});
  ModuleId id;
  id.sha256[0] = std::byte{7};

  const auto refusedSigner =
      list.add(revoke(stranger, id, ModuleRevocationReason::Withdrawn));
  ASSERT_FALSE(refusedSigner);
  EXPECT_EQ(refusedSigner.error().kind, FaultKind::Refused);
  EXPECT_EQ(list.snapshot()->find(id), nullptr);

  auto forged   = revoke(trusted, id, ModuleRevocationReason::Withdrawn);
  forged.reason = ModuleRevocationReason::Malicious; // not what was signed
  EXPECT_FALSE(list.add(forged));
  EXPECT_EQ(list.version(), 0U);

  const auto before = list.snapshot();
  ASSERT_TRUE(list.add(
      revoke(trusted, id, ModuleRevocationReason::Withdrawn, std::nullopt, 2)));
  EXPECT_EQ(before->find(id), nullptr) << "a snapshot never changes";
  ASSERT_NE(list.snapshot()->find(id), nullptr);
  // An older record leaves the newer one in place; nothing removes it.
  ASSERT_TRUE(list.add(revoke(trusted, id, ModuleRevocationReason::Vulnerable,
                              std::nullopt, 1)));
  EXPECT_EQ(list.snapshot()->find(id)->reason,
            ModuleRevocationReason::Withdrawn);
  EXPECT_EQ(list.version(), 1U);
}

TEST(ModuleLinkedCallTest, ARecordSignsUnderItsOwnDomain) {
  const auto key = signer();
  ModuleId id;
  id.sha256[3]            = std::byte{9};
  const auto record       = revoke(key, id, ModuleRevocationReason::Superseded);
  const std::string bytes = revocationSigningBytes(record);
  const std::span<const std::uint8_t> message{
      reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()};
  EXPECT_TRUE(key.verifyWithDomain(key.publicKey(), kModuleRevocationDomain,
                                   message, record.signature));
  EXPECT_FALSE(key.verify(key.publicKey(), message, record.signature))
      << "the signature must not check without the domain";
  // The record survives encoding, and a non-canonical spelling is refused.
  const auto encoded = encodeRevocation(record);
  const auto decoded = decodeRevocation(encoded);
  ASSERT_TRUE(decoded) << decoded.error().message;
  EXPECT_EQ(*decoded, record);
  EXPECT_FALSE(decodeRevocation(encoded + "x"));
}

TEST(ModuleLinkedCallTest, TheSetPersistsAndReloads) {
  const auto key = signer();
  const auto dir = test_support::scratchRoot() / "linked_call_revocations";
  std::filesystem::create_directories(dir);
  const auto file = dir / "revocations.bencode";
  std::filesystem::remove(file);
  ModuleId first;
  first.sha256[0] = std::byte{1};
  ModuleId second;
  second.sha256[0] = std::byte{2};
  {
    RevocationList list({key.publicKey()});
    ASSERT_TRUE(list.add(
        revoke(key, first, ModuleRevocationReason::Vulnerable, second)));
    ASSERT_TRUE(list.save(file));
    ASSERT_TRUE(
        list.add(revoke(key, second, ModuleRevocationReason::Withdrawn)));
    ASSERT_TRUE(list.save(file));
    ASSERT_TRUE(list.save(file)); // nothing new: the file does not grow
  }
  RevocationList reloaded({key.publicKey()});
  const auto skipped = reloaded.load(file);
  ASSERT_TRUE(skipped) << skipped.error().message;
  EXPECT_EQ(*skipped, 0U);
  ASSERT_NE(reloaded.snapshot()->find(first), nullptr);
  EXPECT_EQ(reloaded.snapshot()->find(first)->supersededBy, second);
  ASSERT_NE(reloaded.snapshot()->find(second), nullptr);
  EXPECT_EQ(reloaded.snapshot()->byId.size(), 2U);
  // A list that trusts another key takes none of them.
  RevocationList stranger({signer().publicKey()});
  const auto none = stranger.load(file);
  ASSERT_TRUE(none);
  EXPECT_EQ(*none, 2U);
  EXPECT_TRUE(stranger.snapshot()->byId.empty());
  std::filesystem::remove_all(dir);
}

// -- kinds ------------------------------------------------------------------

TEST(ModuleLinkedCallTest, ALinkToAGraphEntryIsUnsupportedByKind) {
  Links f;
  // lib:dep exports `scale` as a GraphEntry: not a callable kind.
  const CellRef s     = f.arena.makeCell();
  const CellRef clear = f.op(OpcodeKind::StreamClear, {}, {s});
  f.spin(clear, f.op(OpcodeKind::Halt, {}));
  const auto dep = f.module("lib:dep", [&](ModuleBuilder &b) {
    const auto entry = b.addDefinition(clear);
    const auto out   = b.addDefinition(s);
    ASSERT_TRUE(entry && out);
    ASSERT_TRUE(b.addExport({.key        = "scale",
                             .kind       = SymbolKind::GraphEntry,
                             .definition = *entry,
                             .outputs    = {*out}}));
  });
  ASSERT_TRUE(dep) << dep.error().message;
  const auto refused = f.module("lib:caller", f.callerOf(dep->id, 1));
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  EXPECT_THAT(refused.error().message, HasSubstr("GraphEntry"));
}

// -- the VM path alone -------------------------------------------------------

TEST(ModuleLinkedCallTest, WithoutAResolverTheVmRefusesAsUnsupported) {
  Links f;
  f.vm.setLinkResolver({});
  EXPECT_FALSE(f.vm.hasLinkResolver());
  const auto site = f.core.makeReference(f.arena.makeCell());
  ASSERT_TRUE(site);
  const CellRef linked = f.vm.mintOpcode(OpcodeKind::LinkedCall, "#TEST");
  f.core.bindInput(linked, *site);
  const auto cursor = f.vm.spawnCursor(linked, "linked");
  const auto run    = f.vm.run(cursor, 10);
  EXPECT_FALSE(run.success);
  EXPECT_EQ(run.faultKind(), FaultKind::Unsupported);
  EXPECT_THAT(run.errorMessage, HasSubstr("ext.linked-calls"));
}

} // namespace
} // namespace zigzag::vortex::abi
