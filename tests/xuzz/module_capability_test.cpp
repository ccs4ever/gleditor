// ext.capabilities (vortex-module-abi-extensions.md §5, OAF-36): structured
// capability scopes, a module's request (a module-level payload), host
// grants with attenuation and revocation, and enforcement for ScopeKind
// Service, the one kind this card registers.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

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

TEST(ModuleCapabilityRequestTest, ARoundTripOfEveryKindReadsBack) {
  AbiFixture f;
  auto builder = oneRoutine(f, "lib:cap");
  const std::vector<CapabilityRequest> requests{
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
  declareOne(builder, f, requests);
  const Published published = publish(f, builder);
  const auto id             = published.id;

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
