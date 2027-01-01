// Mesh admission by programRef (vortex-module-abi.md §6.10, §16.1 "Mesh and
// store"): a module-backed actor's adapter writes the root ModuleId into
// programRef, which the actor runtime compares for equality and the
// receiving context resolves exactly; the job path keeps shipping a flattened
// artifact as an ImmutableJob. No wire form changes (U-Q3, OAF-22).
#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <unordered_map>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/mesh_actor.hpp"
#include "common/xanadu/vortex/mesh_jobs.hpp"
#include "common/xanadu/vortex/module_capability.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "module_test_support.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;
using xanadu::identity::Fingerprint;
using xanadu::identity::MessageType;
using zigzag::vortex::mesh::ActorError;
using zigzag::vortex::mesh::ActorExecution;
using zigzag::vortex::mesh::ActorGrant;
using zigzag::vortex::mesh::ActorMessage;
using zigzag::vortex::mesh::ActorPid;
using zigzag::vortex::mesh::MeshActorRuntime;
using namespace std::chrono_literals;

const auto wall = std::chrono::system_clock::time_point(1000s);

/// A context with `lib:add` (constant @p k) published.
struct Published {
  AbiFixture f;
  PublishResult done;
  ModuleSetHandle &set{done.set};
  ModuleId id{f.context->lookup(set, "lib:add").value()};

  explicit Published(const std::int64_t k = 7) : done(publishAdder(f, k)) {}

  static PublishResult publishAdder(AbiFixture &f, const std::int64_t k) {
    auto builder    = oneRoutine(f, "lib:add", "f", k);
    const auto made = builder.finish(*f.context, {});
    EXPECT_TRUE(made) << made.error().message;
    auto done = f.context->publish(std::nullopt, {{*made}}, {});
    EXPECT_TRUE(done) << done.error().message;
    // A held ModuleHandle names the generation; released, a replacement at
    // its path retires it.
    std::ignore = f.context->release(*made);
    return std::move(*done);
  }
};

ActorMessage spawnOf(const std::string &programRef,
                     const std::string &requestId = "spawn-1") {
  ActorMessage request;
  request.type          = MessageType::ActorSpawn;
  request.requestId     = requestId;
  request.source        = ActorPid{"requester", "client", 1, 1};
  request.programRef    = programRef;
  request.hashcashStamp = "verified-by-authorizer";
  request.capability    = "signed-grant";
  return request;
}

ActorGrant grantFor(const std::string &programRef) {
  return {programRef,  "sha256:immutable-base",
          100000,      10000,
          0,           32768,
          100,         65536,
          wall + 100s, true};
}

// The adapter admits a spawn whose programRef is a ModuleId the receiving
// context's set holds, by instantiating it there: the id pins the closure,
// so a programRef naming another module is refused, and so is a grant whose
// programRef is not the request's.
TEST(ModuleMeshAdmissionTest, AModuleBackedActorIsPinnedByProgramRef) {
  Published published;
  Published other(9);
  ASSERT_NE(published.id, other.id);
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  runtime.trustNode("requester", identity);
  std::optional<ModuleId> admitted;
  runtime.setAuthorizer([&](const Fingerprint &, const ActorMessage &request)
                            -> std::expected<ActorGrant, ActorError> {
    const auto id = programRefModule(request.programRef);
    if (!id) return std::unexpected(ActorError::NotAuthorized);
    const auto instance =
        published.f.context->instantiate(published.set, *id, {});
    if (!instance) return std::unexpected(ActorError::NotAuthorized);
    admitted = *id;
    return grantFor(request.programRef);
  });
  runtime.setExecutor(
      [](const ActorExecution &, zigzag::vortex::WorkerContext &)
          -> std::expected<std::string, ActorError> { return "ok"; });

  ASSERT_TRUE(
      runtime.spawn(identity, spawnOf(moduleProgramRef(published.id)), wall));
  EXPECT_EQ(admitted, published.id);
  EXPECT_EQ(
      runtime
          .spawn(identity, spawnOf(moduleProgramRef(other.id), "spawn-2"), wall)
          .error(),
      ActorError::NotAuthorized)
      << "a module the receiving set does not hold";
  EXPECT_EQ(
      runtime.spawn(identity, spawnOf("not-a-module", "spawn-3"), wall).error(),
      ActorError::NotAuthorized);

  // The runtime's own check: the grant pins the request's programRef.
  runtime.setAuthorizer([&](const Fingerprint &, const ActorMessage &) {
    return std::expected<ActorGrant, ActorError>(
        grantFor(moduleProgramRef(other.id)));
  });
  EXPECT_EQ(runtime
                .spawn(identity,
                       spawnOf(moduleProgramRef(published.id), "spawn-4"), wall)
                .error(),
            ActorError::NotAuthorized);
}

// An actor's allowance of text is for what its program makes. The code of the
// modules it calls into does not count, whoever's executor makes them ready.
TEST(ModuleMeshAdmissionTest, AModulesCodeIsNoPartOfAnActorsAllowance) {
  // What is left of it when the code comes, which is longer.
  constexpr std::size_t kLeft = 8;
  Published published;
  auto &f             = published.f;
  auto options        = zigzag::vortex::mesh::ActorOptions{};
  options.makeContext = [&f](const zigzag::Manifold *,
                             const xanadu::SpanReader *) {
    // The fixture owns it.
    return std::shared_ptr<zigzag::vortex::WorkerContext>(
        std::shared_ptr<void>{}, &f.worker);
  };
  MeshActorRuntime runtime("worker", 1, options);
  Fingerprint identity;
  runtime.trustNode("requester", identity);
  runtime.setAuthorizer([&](const Fingerprint &, const ActorMessage &request) {
    auto grant            = grantFor(request.programRef);
    grant.maxInstructions = 10'000'000;
    grant.maxCells        = 1'000'000;
    grant.maxOutputBytes  = 1024;
    return std::expected<ActorGrant, ActorError>(grant);
  });
  std::size_t code = 0;
  std::string refused;
  bool fits    = false;
  bool stopped = false;
  runtime.setExecutor([&](const ActorExecution &,
                          zigzag::vortex::WorkerContext &context)
                          -> std::expected<std::string, ActorError> {
    auto &arena = context.arena;
    (void)arena.intern(
        std::string(*arena.scratchLimit() - arena.scratchBytes() - kLeft, 'x'));
    const auto start  = arena.scratchEnd();
    const auto module = findModuleByPath(context.core, "lib:add");
    if (!module) return std::unexpected(ActorError::ExecutionFailed);
    refused = context.vm.preparePlainImage(*module).value_or("");
    code    = arena.scratchEnd() - start;
    (void)arena.intern(std::string(kLeft, 'x'));
    fits = true;
    try {
      (void)arena.intern("x");
    } catch (const zigzag::BudgetExhausted &) {
      stopped = true;
    }
    return "ok";
  });
  const auto pid = runtime.spawn(identity, spawnOf("program"), wall);
  ASSERT_TRUE(pid);
  ASSERT_TRUE(runtime.wake(*pid));
  ASSERT_TRUE(runtime.pumpOne(wall));
  EXPECT_EQ(refused, "");
  EXPECT_GT(code, kLeft);
  EXPECT_TRUE(fits);
  EXPECT_TRUE(stopped) << "what the program makes still counts";
}

// The job path still decodes as an ImmutableJob, pinned by its artifact's
// hash; a module id in its place is not a job.
TEST(ModuleMeshAdmissionTest, TheJobPathStillDecodesAsAnImmutableJob) {
  Published published;
  zigzag::vortex::mesh::ImmutableJob job;
  job.program.bytes.fill(0x5A);
  job.budget         = {1'000'000, 100'000, 100, 1'000'000};
  job.requester      = {std::string(40, 'A'), std::string(64, 'b'), 7};
  const auto encoded = zigzag::vortex::mesh::encodeJob(job);
  const auto decoded = zigzag::vortex::mesh::decodeJob(encoded);
  ASSERT_TRUE(decoded) << decoded.error();
  EXPECT_EQ(zigzag::vortex::mesh::encodeJob(*decoded), encoded);
  EXPECT_FALSE(zigzag::vortex::mesh::decodeJob(moduleProgramRef(published.id)));
  EXPECT_FALSE(programRefModule(encoded)) << "a job is never a module";
}

// Resume looks the ModuleId up in the receiving runtime's published set and
// never means "latest": after a new generation replaces the old at its
// path, the old id is MissingModule and the new one resolves.
TEST(ModuleMeshAdmissionTest, ResumeAfterPublishNeverMeansLatest) {
  Published published;
  auto builder    = oneRoutine(published.f, "lib:add", "f", 11);
  const auto made = builder.finish(*published.f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto replaced = published.f.context->publish(
      published.set, {{*made}}, {.replaceExistingPath = true});
  ASSERT_TRUE(replaced) << replaced.error().message;
  std::ignore      = published.f.context->release(*made);
  const auto newer = published.f.context->lookup(replaced->set, "lib:add");
  ASSERT_TRUE(newer);
  ASSERT_NE(*newer, published.id);

  const auto old = published.f.context->instantiate(
      replaced->set, *programRefModule(moduleProgramRef(published.id)), {});
  ASSERT_FALSE(old);
  EXPECT_EQ(old.error().kind, FaultKind::MissingModule);
  EXPECT_TRUE(published.f.context->instantiate(
      replaced->set, *programRefModule(moduleProgramRef(*newer)), {}));
}

// §5.6's "Admission" row: an authorizer that inspects a module's
// capabilityRequests (ext.capabilities, OAF-36) and passes the matching
// ServiceScope grants to instantiate, admitting the same programRef twice
// (once standing in for the spawn path and once for the resume path, core
// §10: resume re-admits through the authorizer under a fresh capability, so
// a stored grant is never reused — the authorizer runs again and must reach
// the same answer from the same module). The host state the authorizer and
// the executor share (extensions §5.3) is this test's own map, keyed by
// programRef, of the grant each admission chose.
TEST(ModuleMeshAdmissionTest,
     AnAuthorizerThatGrantsByCapabilityRequestAdmitsTheSameProgramRefTwice) {
  AbiFixture f;
  f.runtime->enableExtension(std::string{kCapabilitiesExtension});
  auto builder = oneRoutine(f, "lib:cap-admit");
  const auto dims = ensureModuleDimensions(f.core);
  ASSERT_TRUE(dims) << dims.error().message;
  const std::vector<CapabilityRequest> requests{
      {.scope = ServiceScope{.service = "a.service"}, .required = true}};
  ASSERT_TRUE(declareCapabilities(builder, f.core, *dims, requests));
  auto made = builder.finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const ModuleHandle moduleHandle = *made;
  const auto moduleInfo           = f.context->inspect(moduleHandle);
  ASSERT_TRUE(moduleInfo) << moduleInfo.error().message;
  const ModuleId id = *moduleInfo->id;
  auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done) << done.error().message;
  const ModuleSetHandle set = done->set;

  // Host-side state the authorizer and executor share (extensions §5.3): the
  // grant each admission computed, by programRef, and which module id each
  // admission instantiated.
  std::unordered_map<std::string, std::uint64_t> grantOf;
  std::optional<ModuleId> admitted;
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  runtime.trustNode("requester", identity);
  runtime.setAuthorizer(
      [&](const Fingerprint &, const ActorMessage &request)
          -> std::expected<ActorGrant, ActorError> {
        const auto moduleId = programRefModule(request.programRef);
        if (!moduleId || *moduleId != id)
          return std::unexpected(ActorError::NotAuthorized);
        const auto info = f.context->inspect(moduleHandle);
        if (!info) return std::unexpected(ActorError::NotAuthorized);
        std::vector<GrantSpec> grants;
        for (const auto &capability : info->capabilityRequests)
          if (kindOf(capability.scope) == ScopeKind::Service)
            grants.push_back({.scope = capability.scope});
        const auto instance = f.context->instantiate(
            set, *moduleId, {.grants = grants});
        if (!instance) return std::unexpected(ActorError::NotAuthorized);
        const auto instanceGrants = f.context->grants(*instance);
        if (!instanceGrants.empty())
          grantOf[request.programRef] = instanceGrants.front().id;
        admitted = *moduleId;
        return grantFor(request.programRef);
      });
  runtime.setExecutor(
      [](const ActorExecution &, zigzag::vortex::WorkerContext &)
          -> std::expected<std::string, ActorError> { return "ok"; });

  const std::string programRef = moduleProgramRef(id);
  ASSERT_TRUE(runtime.spawn(identity, spawnOf(programRef, "spawn-1"), wall));
  EXPECT_EQ(admitted, id);
  ASSERT_TRUE(grantOf.contains(programRef));
  const std::uint64_t spawnGrant = grantOf.at(programRef);

  admitted.reset();
  // Stands in for the resume path: a fresh admission of the same programRef,
  // which must reach the authorizer again (core §10) rather than reuse the
  // spawn's instance or grant.
  ASSERT_TRUE(runtime.spawn(identity, spawnOf(programRef, "spawn-2"), wall));
  EXPECT_EQ(admitted, id) << "the same programRef is admitted again";
  ASSERT_TRUE(grantOf.contains(programRef));
  EXPECT_NE(grantOf.at(programRef), spawnGrant)
      << "each admission is its own instance and its own grant id (core "
         "§10: resume never reuses a stored grant)";
}

} // namespace
} // namespace module_test
