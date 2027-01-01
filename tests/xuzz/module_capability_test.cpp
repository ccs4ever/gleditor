// ext.capabilities (vortex-module-abi-extensions.md §5, OAF-36): structured
// capability scopes, a module's request (a module-level payload), host
// grants with attenuation and revocation, and enforcement for ScopeKind
// Service, the one kind this card registers.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_capability.hpp"
#include "module_package_support.hpp"
#include "module_test_support.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;
using ::testing::HasSubstr;

constexpr std::string_view kContract = "vql.contract-executor";

std::optional<RefusalReason> reasonOf(const Fault &fault) {
  if (const auto *detail = std::get_if<RefusalDetail>(&fault.detail))
    return detail->reason;
  return std::nullopt;
}
const ExtensionDetail *extensionOf(const Fault &fault) {
  return std::get_if<ExtensionDetail>(&fault.detail);
}

template <class E>
void declareOne(ModuleBuilder &builder, E &engine,
                const std::vector<CapabilityRequest> &requests) {
  const auto dims = ensureModuleDimensions(engine.core);
  ASSERT_TRUE(dims) << dims.error().message;
  const auto done = declareCapabilities(builder, engine.core, *dims, requests);
  ASSERT_TRUE(done) << done.error().message;
}

/// Mints a MatchContract instruction (in>=2, out>=1) and adds it to the
/// builder's op enumeration, so the module "reaches" vql.contract-executor
/// without needing a real executor: the sandbox scan never runs it. The
/// module must also declare the service it reaches (checkOpcodeRows), so
/// this records it as required.
template <class E> void addContractRow(ModuleBuilder &builder, E &engine) {
  const CellRef a   = engine.arena.makeScalarCell(std::int64_t{1});
  const CellRef b   = engine.arena.makeScalarCell(std::int64_t{2});
  const CellRef out = engine.arena.makeCell();
  const CellRef match =
      engine.vm.mintOpcode(OpcodeKind::MatchContract, "#MATCH_CONTRACT");
  engine.core.bindInput(match, a);
  engine.core.bindInput(match, b);
  engine.core.bindOutput(match, out);
  ASSERT_TRUE(builder.addOp(match));
  ASSERT_TRUE(builder.addService(
      {.service = std::string{kContract}, .minVersion = 1, .required = true}));
}

/// A base whose setup installs vql.contract-executor as a provided service
/// (no real executor), so `finish`'s MissingService check passes for a
/// module that declares the service required.
const ContextBase kContractBase{
    .manifold = nullptr, .reader = nullptr, .setup = [](VortexVM &) {
      return std::vector<ProvidedService>{{std::string{kContract}, 1}};
    }};

/// Builds, finishes and publishes @p builder, returning its set and id.
struct Published {
  ModuleSetHandle set;
  ModuleId id;
};
Published publish(AbiFixture &f, ModuleBuilder &builder) {
  auto made = builder.finish(*f.context, {});
  EXPECT_TRUE(made) << made.error().message;
  const auto info = f.context->inspect(*made);
  EXPECT_TRUE(info);
  auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  EXPECT_TRUE(done) << done.error().message;
  return {done->set, *info->id};
}

// -- the request: writer, reader, identity ------------------------------------

/// One request of each ScopeKind, in ScopeKind ordinal order, so a test can
/// check inspect's list back against it kind by kind (§5.6's "Round trip"
/// row).
std::vector<CapabilityRequest> sixScopeRequests() {
  return {
      {.scope    = StoreScope{.store = "home", .access = Access::Write},
       .required = false},
      {.scope    = PublicationScope{.publisher = std::string(64, 'a'),
                                    .salt      = "s",
                                    .access    = Access::Read},
       .required = true},
      {.scope    = SpanScope{.scroll = "scroll",
                             .start  = 10,
                             .length = 20,
                             .access = Access::Read},
       .required = false},
      {.scope    = EndpointScope{.scheme = Scheme::Tcp,
                                 .host   = "example.org",
                                 .port   = 4242},
       .required = false},
      {.scope = ServiceScope{.service = "a.service"}, .required = true},
      {.scope = TargetScope{.target = "vortex.vm"}, .required = false},
  };
}

TEST(ModuleCapabilityRequestTest, ARoundTripOfEveryKindReadsBack) {
  AbiFixture f;
  auto builder        = oneRoutine(f, "lib:cap");
  const auto requests = sixScopeRequests();
  declareOne(builder, f, requests);
  auto made = builder.finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto info = f.context->inspect(*made);
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_EQ(info->capabilityRequests.size(), requests.size())
      << "inspect must return all six declared records (§5.6)";
  for (std::size_t i = 0; i < requests.size(); ++i) {
    EXPECT_EQ(zigzag::vortex::abi::kindOf(info->capabilityRequests[i].scope),
              zigzag::vortex::abi::kindOf(requests[i].scope))
        << i;
    EXPECT_EQ(info->capabilityRequests[i].required, requests[i].required) << i;
  }
  EXPECT_EQ(std::get<StoreScope>(info->capabilityRequests[0].scope).store,
            "home");
  EXPECT_EQ(
      std::get<PublicationScope>(info->capabilityRequests[1].scope).publisher,
      std::string(64, 'a'));
  EXPECT_EQ(std::get<ServiceScope>(info->capabilityRequests[4].scope).service,
            "a.service");
  EXPECT_EQ(std::get<TargetScope>(info->capabilityRequests[5].scope).target,
            "vortex.vm");
  auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done) << done.error().message;
  const auto id = *info->id;

  auto builder2 = oneRoutine(f, "lib:cap-bare");
  auto made2    = builder2.finish(*f.context, {});
  ASSERT_TRUE(made2) << made2.error().message;
  const auto bareInfo = f.context->inspect(*made2);
  ASSERT_TRUE(bareInfo);
  EXPECT_TRUE(bareInfo->capabilityRequests.empty());

  auto set = f.context->moduleSet();
  ASSERT_TRUE(set);
  const auto handle = f.context->lookup(*set, "lib:cap");
  ASSERT_TRUE(handle);
  EXPECT_EQ(*handle, id);
}

// A module with the same six requests, packaged (signed and exported to a
// store) and imported into a fresh context through verifyAndLink: inspect
// still returns all six records on the imported module, the other half of
// §5.6's "Round trip" row (builds, packages, imports).
TEST(ModuleCapabilityRequestTest,
     APackagedAndImportedModuleKeepsAllSixRecords) {
  Engine engine;
  auto builder    = oneRoutine(engine, "lib:cap-pkg");
  const auto dims = ensureModuleDimensions(engine.core);
  ASSERT_TRUE(dims) << dims.error().message;
  const auto requests = sixScopeRequests();
  ASSERT_TRUE(declareCapabilities(builder, engine.core, *dims, requests));
  auto built = builder.build();
  ASSERT_TRUE(built) << built.error().message;

  xanadu::Store store;
  authorStore(engine, built->module, store);
  Author author;
  const auto bytes = packModule(store, author.signer);
  ASSERT_TRUE(bytes) << bytes.error().message;

  AbiFixture f;
  test_support::ScopedTempDir directory("cap_pkg");
  const auto linked = f.context->verifyAndLink(
      {.bytes = *bytes, .directory = directory.path() / "store"}, {});
  ASSERT_TRUE(linked) << linked.error().message;
  ASSERT_TRUE(f.context->publish(std::nullopt, {{*linked}}, {}));

  const auto info = f.context->inspect(*linked);
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_EQ(info->capabilityRequests.size(), requests.size());
  for (std::size_t i = 0; i < requests.size(); ++i)
    EXPECT_EQ(zigzag::vortex::abi::kindOf(info->capabilityRequests[i].scope),
              zigzag::vortex::abi::kindOf(requests[i].scope))
        << i;
}

TEST(ModuleCapabilityRequestTest, EmptyRequestListIsRefused) {
  AbiFixture f;
  auto builder    = oneRoutine(f, "lib:cap-empty");
  const auto dims = ensureModuleDimensions(f.core);
  ASSERT_TRUE(dims);
  const auto refused = declareCapabilities(builder, f.core, *dims, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
  EXPECT_EQ(reasonOf(refused.error()), RefusalReason::MalformedDescriptor);
}

TEST(ModuleCapabilityIdentityTest,
     ARequestChangesTheModuleIdAndNoRequestKeepsIt) {
  AbiFixture plain;
  auto plainBuilder = oneRoutine(plain, "lib:cap-id");
  auto plainMade    = plainBuilder.finish(*plain.context, {});
  ASSERT_TRUE(plainMade) << plainMade.error().message;
  const auto plainInfo = plain.context->inspect(*plainMade);
  ASSERT_TRUE(plainInfo);

  AbiFixture withRequest;
  auto requestBuilder = oneRoutine(withRequest, "lib:cap-id");
  declareOne(requestBuilder, withRequest,
             {{.scope = ServiceScope{.service = "x"}, .required = false}});
  auto requestMade = requestBuilder.finish(*withRequest.context, {});
  ASSERT_TRUE(requestMade) << requestMade.error().message;
  const auto requestInfo = withRequest.context->inspect(*requestMade);
  ASSERT_TRUE(requestInfo);

  EXPECT_NE(plainInfo->id, requestInfo->id);
}

// -- attenuation (a pure function, no runtime needed) -------------------------

TEST(ScopeContainmentTest, EqualAndNarrowerSucceedWiderAndCrossKindDoNot) {
  const Scope store = StoreScope{.store = "home", .access = Access::Read};
  EXPECT_TRUE(isContained(store, store));
  EXPECT_FALSE(isContained(
      store, Scope{StoreScope{.store = "other", .access = Access::Read}}));
  EXPECT_FALSE(
      isContained(Scope{StoreScope{.store = "home", .access = Access::Read}},
                  Scope{StoreScope{.store = "home", .access = Access::Write}}))
      << "a write cannot be attenuated from a read";
  EXPECT_TRUE(
      isContained(Scope{StoreScope{.store = "home", .access = Access::Write}},
                  Scope{StoreScope{.store = "home", .access = Access::Read}}));

  const Scope span = SpanScope{
      .scroll = "s", .start = 10, .length = 20, .access = Access::Read};
  EXPECT_TRUE(isContained(
      span,
      Scope{SpanScope{
          .scroll = "s", .start = 15, .length = 5, .access = Access::Read}}))
      << "narrower";
  EXPECT_FALSE(isContained(
      span,
      Scope{SpanScope{
          .scroll = "s", .start = 10, .length = 21, .access = Access::Read}}))
      << "one byte wider";
  EXPECT_FALSE(isContained(
      span, Scope{PublicationScope{
                .publisher = "p", .salt = "", .access = Access::Read}}))
      << "a different kind is never contained";

  const Scope publication =
      PublicationScope{.publisher = "p", .salt = "s1", .access = Access::Read};
  EXPECT_FALSE(
      isContained(publication,
                  Scope{PublicationScope{
                      .publisher = "p", .salt = "s2", .access = Access::Read}}))
      << "a different salt is a different scope";

  const Scope endpoint =
      EndpointScope{.scheme = Scheme::Https, .host = "h", .port = 443};
  EXPECT_TRUE(isContained(endpoint, endpoint));
  EXPECT_FALSE(isContained(
      endpoint,
      Scope{EndpointScope{.scheme = Scheme::Https, .host = "h", .port = 444}}));
}

// -- enforcement: ScopeKind::Service -----------------------------------------

struct Capabilities : AbiFixture {
  Capabilities() : AbiFixture({}, &kContractBase) {
    runtime->enableExtension(std::string{kCapabilitiesExtension});
  }
};

TEST(ModuleCapabilityEnforcementTest,
     EnablingTheExtensionRegistersServiceOnly) {
  AbiFixture f;
  EXPECT_FALSE(f.runtime->hasScope(ScopeKind::Service));
  f.runtime->enableExtension(std::string{kCapabilitiesExtension});
  EXPECT_TRUE(f.runtime->hasScope(ScopeKind::Service));
  EXPECT_FALSE(f.runtime->hasScope(ScopeKind::Store));
  EXPECT_FALSE(f.runtime->hasScope(ScopeKind::Target));
}

TEST(ModuleCapabilityEnforcementTest,
     ARequiredServiceGrantRunsAndItsAbsenceIsServiceForbidden) {
  Capabilities f;
  auto builder = oneRoutine(f, "lib:cap-svc");
  addContractRow(builder, f);
  declareOne(builder, f,
             {{.scope    = ServiceScope{.service = std::string{kContract}},
               .required = true}});
  const Published published = publish(f, builder);

  // Without a grant: a forced Full profile with no granted services, so the
  // contract row is ServiceForbidden.
  const auto refused = f.context->instantiate(published.set, published.id, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Refused);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::ServiceForbidden);

  // With a matching grant: it runs.
  const InstanceOptions granted{
      .grants = {{.scope = ServiceScope{.service = std::string{kContract}}}}};
  const auto accepted =
      f.context->instantiate(published.set, published.id, granted);
  EXPECT_TRUE(accepted) << accepted.error().message;
}

TEST(ModuleCapabilityEnforcementTest,
     AnUnenforcedRequiredRequestIsUnsupported) {
  Capabilities f;
  auto builder = oneRoutine(f, "lib:cap-store");
  declareOne(builder, f,
             {{.scope    = StoreScope{.store = "home", .access = Access::Read},
               .required = true}});
  const Published published = publish(f, builder);
  const auto refused = f.context->instantiate(published.set, published.id, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = extensionOf(refused.error());
  ASSERT_NE(detail, nullptr);
  EXPECT_THAT(detail->id, HasSubstr("store"));
}

TEST(ModuleCapabilityEnforcementTest,
     TargetDeclarationsLeaveTargetGrantsUnenforced) {
  Capabilities f;
  f.runtime->enableExtension("ext.targets");
  const TargetScope target{.target = "vortex.vm"};
  const InstanceOptions options{.grants = {{.scope = target}}};

  auto required = oneRoutine(f, "lib:cap-target-required");
  declareOne(required, f, {{.scope = target, .required = true}});
  const Published requiredModule = publish(f, required);
  const auto unsupported =
      f.context->instantiate(requiredModule.set, requiredModule.id, options);
  ASSERT_FALSE(unsupported);
  EXPECT_EQ(unsupported.error().kind, FaultKind::Unsupported);
  const auto *detail = extensionOf(unsupported.error());
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->id, "ext.capabilities.scope.target");

  auto optional = oneRoutine(f, "lib:cap-target-optional");
  declareOne(optional, f, {{.scope = target, .required = false}});
  const Published optionalModule = publish(f, optional);
  const auto refused =
      f.context->instantiate(optionalModule.set, optionalModule.id, options);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::ScopeNotEnforced);
}

TEST(ModuleCapabilityEnforcementTest, AnOptionalUnenforcedRequestIsIgnored) {
  Capabilities f;
  auto builder = oneRoutine(f, "lib:cap-store-opt");
  declareOne(builder, f,
             {{.scope    = StoreScope{.store = "home", .access = Access::Read},
               .required = false}});
  const Published published = publish(f, builder);
  const auto accepted = f.context->instantiate(published.set, published.id, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

TEST(ModuleCapabilityEnforcementTest, AGrantOfAnUnenforcedKindIsRefused) {
  Capabilities f;
  auto builder              = oneRoutine(f, "lib:cap-grant-store");
  const Published published = publish(f, builder);
  const InstanceOptions options{
      .grants = {
          {.scope = StoreScope{.store = "home", .access = Access::Read}}}};
  const auto refused =
      f.context->instantiate(published.set, published.id, options);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::ScopeNotEnforced);
}

TEST(ModuleCapabilityEnforcementTest,
     AttenuationAtInstantiateChecksContainment) {
  Capabilities f;
  auto builder              = oneRoutine(f, "lib:cap-attenuate");
  const Published published = publish(f, builder);

  const InstanceOptions parentOptions{
      .grants = {{.scope = ServiceScope{.service = "a"}}}};
  const auto parentInstance =
      f.context->instantiate(published.set, published.id, parentOptions);
  ASSERT_TRUE(parentInstance) << parentInstance.error().message;
  const auto parentGrants = f.context->grants(*parentInstance);
  ASSERT_EQ(parentGrants.size(), 1u);
  const std::uint64_t parentId = parentGrants.front().id;

  const InstanceOptions badChild{
      .grants = {{.scope = ServiceScope{.service = "b"}, .parent = parentId}}};
  const auto bad =
      f.context->instantiate(published.set, published.id, badChild);
  ASSERT_FALSE(bad);
  EXPECT_EQ(refusalOf(bad.error()), RefusalReason::NotAttenuated);

  const InstanceOptions goodChild{
      .grants = {{.scope = ServiceScope{.service = "a"}, .parent = parentId}}};
  const auto good =
      f.context->instantiate(published.set, published.id, goodChild);
  EXPECT_TRUE(good) << good.error().message;
}

TEST(ModuleCapabilityEnforcementTest,
     AGrantWithAnUnknownParentIsNotAttenuated) {
  Capabilities f;
  auto builder              = oneRoutine(f, "lib:cap-orphan");
  const Published published = publish(f, builder);
  const InstanceOptions options{
      .grants = {{.scope = ServiceScope{.service = "a"}, .parent = 99999}}};
  const auto refused =
      f.context->instantiate(published.set, published.id, options);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::NotAttenuated);
}

// -- revocation and the grant table -------------------------------------------

TEST(ModuleCapabilityGrantTest, GrantsOfAnInstanceAreListedAndRevocable) {
  Capabilities f;
  auto builder              = oneRoutine(f, "lib:cap-grants");
  const Published published = publish(f, builder);
  const InstanceOptions options{
      .grants = {{.scope = ServiceScope{.service = "a"}}}};
  const auto instance =
      f.context->instantiate(published.set, published.id, options);
  ASSERT_TRUE(instance) << instance.error().message;

  const auto grants = f.context->grants(*instance);
  ASSERT_EQ(grants.size(), 1u);
  EXPECT_EQ(std::get<ServiceScope>(grants.front().scope).service, "a");

  EXPECT_TRUE(f.context->revokeGrant(grants.front().id));
  // Idempotent: revoking the same grant again still succeeds.
  EXPECT_TRUE(f.context->revokeGrant(grants.front().id));
  const auto unknown = f.context->revokeGrant(999999);
  ASSERT_FALSE(unknown);
  EXPECT_EQ(unknown.error().kind, FaultKind::InvalidHandle);
}

/// Binds @p path's export "f" on @p instance and invokes it with no
/// arguments, in a scope of its own.
Invocation invokeF(AbiFixture &f, const Published &m,
                   const InstanceHandle instance) {
  const auto symbol = f.context->resolve(m.set, "lib:cap-rev", ExportKey{"f"});
  EXPECT_TRUE(symbol) << symbol.error().message;
  const auto callee = f.context->bind(*symbol, instance);
  EXPECT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  EXPECT_TRUE(scope);
  return f.context->invoke(*scope,
                           {.callee = *callee, .positional = {}, .named = {}});
}

// §5.6's "Revocation" row, first half: revoking a parent grant refuses the
// next call under the child (vortex-module-abi-extensions.md §5.2's
// "Enforcement" and "Revocation": the effect is at the next entry, because
// arm re-reads the instance's grants; it is not baked into a service list
// once at instantiate, which is the bug this test guards against).
TEST(ModuleCapabilityRevocationTest,
     RevokingAParentGrantRefusesTheNextCallUnderTheChild) {
  Capabilities f;
  auto builder = oneRoutine(f, "lib:cap-rev");
  addContractRow(builder, f);
  declareOne(builder, f,
             {{.scope    = ServiceScope{.service = std::string{kContract}},
               .required = true}});
  const Published published = publish(f, builder);

  const InstanceOptions parentOptions{
      .grants = {{.scope = ServiceScope{.service = std::string{kContract}}}}};
  const auto parentInstance =
      f.context->instantiate(published.set, published.id, parentOptions);
  ASSERT_TRUE(parentInstance) << parentInstance.error().message;
  const auto parentGrants = f.context->grants(*parentInstance);
  ASSERT_EQ(parentGrants.size(), 1u);
  const std::uint64_t parentId = parentGrants.front().id;

  const InstanceOptions childOptions{
      .grants = {{.scope  = ServiceScope{.service = std::string{kContract}},
                  .parent = parentId}}};
  const auto childInstance =
      f.context->instantiate(published.set, published.id, childOptions);
  ASSERT_TRUE(childInstance) << childInstance.error().message;

  // Still granted: the call runs.
  {
    const auto done = invokeF(f, published, *childInstance);
    EXPECT_TRUE(std::holds_alternative<Returned>(done.outcome))
        << (std::get_if<Failed>(&done.outcome)
                ? std::get_if<Failed>(&done.outcome)->fault.message
                : "");
  }

  // Revoking the parent marks every descendant revoked (§5.2): the next
  // call under the child, not the call already run, sees it.
  ASSERT_TRUE(f.context->revokeGrant(parentId));
  const auto after   = invokeF(f, published, *childInstance);
  const auto *failed = std::get_if<Failed>(&after.outcome);
  ASSERT_NE(failed, nullptr);
  EXPECT_EQ(refusalOf(failed->fault), RefusalReason::ServiceForbidden);
}

// §5.6's "Revocation" row, second half: an expired grant refuses at the next
// entry, the same way, without anything revoking it explicitly.
TEST(ModuleCapabilityRevocationTest, AnExpiredGrantRefusesTheNextCall) {
  Capabilities f;
  auto builder = oneRoutine(f, "lib:cap-rev");
  addContractRow(builder, f);
  declareOne(builder, f,
             {{.scope    = ServiceScope{.service = std::string{kContract}},
               .required = true}});
  const Published published = publish(f, builder);

  const auto expiry =
      std::chrono::system_clock::now() + std::chrono::milliseconds(20);
  const InstanceOptions options{
      .grants = {{.scope     = ServiceScope{.service = std::string{kContract}},
                  .expiresAt = expiry}}};
  const auto instance =
      f.context->instantiate(published.set, published.id, options);
  ASSERT_TRUE(instance) << instance.error().message;

  // Still live: the call runs.
  {
    const auto done = invokeF(f, published, *instance);
    EXPECT_TRUE(std::holds_alternative<Returned>(done.outcome))
        << (std::get_if<Failed>(&done.outcome)
                ? std::get_if<Failed>(&done.outcome)->fault.message
                : "");
  }

  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const auto after   = invokeF(f, published, *instance);
  const auto *failed = std::get_if<Failed>(&after.outcome);
  ASSERT_NE(failed, nullptr);
  EXPECT_EQ(refusalOf(failed->fault), RefusalReason::ServiceForbidden);
}

} // namespace
// -- a plain run: the host is asked, and refuses by default -------------------

TEST(ModuleCapabilityPlainRunTest, APlainRunAsksTheHostForWhatAModuleRequests) {
  const CapabilityRequest wanted{.scope = ServiceScope{std::string{kContract}},
                                 .required = true};
  const auto prepared = [&](const CapabilityDecision &decide) {
    auto runtime = Runtime::create({});
    EXPECT_TRUE(runtime);
    (*runtime)->enableExtension(std::string{kCapabilitiesExtension});
    auto context = (*runtime)->createContext(
        {.base = &kContractBase, .grantToPlainRun = decide});
    EXPECT_TRUE(context);
    auto &worker = workerOf(**context);
    auto builder = ModuleBuilder::create(worker.core, "lib:needs", "1");
    EXPECT_TRUE(builder);
    addContractRow(*builder, worker);
    declareOne(*builder, worker, {wanted});
    auto made = builder->finish(**context, {});
    EXPECT_TRUE(made) << (made ? "" : made.error().message);
    EXPECT_TRUE((*context)->publish(std::nullopt, std::array{*made}, {}));
    const auto module = findModuleByPath(worker.core, "lib:needs");
    EXPECT_TRUE(module);
    return worker.vm.preparePlainImage(*module);
  };

  const auto silent = prepared({});
  ASSERT_TRUE(silent);
  EXPECT_NE(silent->find("lib:needs"), std::string::npos) << *silent;
  EXPECT_NE(silent->find(kContract), std::string::npos) << *silent;

  std::vector<std::pair<std::string, CapabilityRequest>> asked;
  const auto refused = prepared([&](const auto &path, const auto &request) {
    asked.emplace_back(path, request);
    return false;
  });
  EXPECT_TRUE(refused);
  ASSERT_EQ(asked.size(), 1U);
  EXPECT_EQ(asked.front().first, "lib:needs");
  EXPECT_EQ(asked.front().second, wanted);

  EXPECT_EQ(prepared([](const auto &, const auto &) { return true; }),
            std::nullopt);
}

} // namespace module_test
