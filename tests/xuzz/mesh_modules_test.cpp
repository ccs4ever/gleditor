/**
 * @file mesh_modules_test.cpp
 * @brief A mesh job sent as source calls the modules of its snapshot,
 *        whichever language each is written in, within the job's own budget
 *        (design/vortex-module-abi-extensions.md §9.3).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../support/module_jobs.hpp"
#include "../support/polyglot_callees.hpp"
#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/module_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"

namespace zigzag::vortex::mesh {
namespace {

namespace fs = std::filesystem;
using namespace test_support::polyglot;
using testing::HasSubstr;
using xanadu::ModuleLanguage;

using MeshModulesTest = ModuleJobs;

/// What a program in each language writes to ask @p callee for 42.
std::string programIn(const Frontend frontend, const Callee &callee) {
  const bool view      = callee.form == Callee::Form::View;
  const bool predicate = callee.form == Callee::Form::Predicate;
  switch (frontend) {
  case Frontend::Vquery:
    return importOf(callee, "import \"", "\" (") + exportOf(callee) + "); " +
           callOf(callee);
  case Frontend::Vicon:
    return importOf(callee, "import \"", "\" (") + exportOf(callee) + ")\n" +
           callOf(callee) + "\n";
  case Frontend::Vlace:
    return importOf(callee, "import \"", "\" (") + exportOf(callee) + ");\n" +
           (view        ? "main"
            : predicate ? "inc 41 _"
                        : "inc 41") +
           "\n";
  case Frontend::Vpl:
    return importOf(callee, "import '", "' (") + exportOf(callee) + ")\n" +
           (view        ? "main"
            : predicate ? "41 inc _"
                        : "inc 41") +
           "\n";
  case Frontend::Vprolog:
    return importOf(callee, ":- import(\"", "\", [") + exportOf(callee) +
           "]).\n?- " + (view ? "main(Y)" : "inc(41, Y)") + ".\n";
  case Frontend::Vagent:
    return "module app:ask\n" + importOf(callee, "import ", " (") +
           exportOf(callee) +
           ")\nagent Ask {\n  var found: Int := 0\n"
           "  on Initialize { found := " +
           callOf(callee) + " }\n}\n";
  case Frontend::Vortex:
    break;
  }
  return {};
}

constexpr Frontend kSources[]{Frontend::Vquery,  Frontend::Vicon,
                              Frontend::Vlace,   Frontend::Vpl,
                              Frontend::Vprolog, Frontend::Vagent};

TEST_F(MeshModulesTest, AJobInEveryLanguageCallsEveryLanguage) {
  for (const auto &callee : kCallees) {
    add(callee.file, callee.source);
    ASSERT_NO_FATAL_FAILURE(file("lib:" + std::string{callee.name}));
  }
  for (const auto frontend : kSources)
    for (const auto &callee : kCallees)
      EXPECT_THAT(ask(frontend, programIn(frontend, callee)), HasSubstr("42"))
          << static_cast<int>(frontend) << " calls " << callee.name;
}

TEST_F(MeshModulesTest, ACompoundViconResultCrossesWhole) {
  add("pair.pl", "pair(X, p(X, [1, two])).\npair(X, q).\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:pair"));
  EXPECT_EQ(ask(Frontend::Vicon, "import \"lib:pair\" (pair)\npair(7, _)\n"),
            "p(7, .(1, .(two, []))) q");
}

TEST_F(MeshModulesTest, AnUnsetVariableIsNotAnEmptyText) {
  const auto answer =
      ask(Frontend::Vagent, "module app:vars\nagent Vars {\n"
                            "  var unset: Opt<Str> := none\n"
                            "  var empty: Str := \"\"\n"
                            "  on Initialize { empty := \"\" }\n}\n");
  EXPECT_EQ(answer, "unset empty=");
}

TEST_F(MeshModulesTest, ATextThatSpellsAValueStaysText) {
  add("words.vlace", "yes = \"42\";\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:words"));
  EXPECT_EQ(
      ask(Frontend::Vquery, "import \"lib:words\" (yes \"-> Str\"); yes()"),
      "42");
  // An agent's own context checks the module's id again as it copies it.
  EXPECT_EQ(ask(Frontend::Vagent,
                "module app:ask\nimport lib:words (yes \"-> Str\")\n"
                "agent Ask {\n  var got: Str := \"\"\n"
                "  on Initialize { got := yes() }\n}\n"),
            "got=42");
}

TEST_F(MeshModulesTest, AModuleTheSnapshotLacksIsRefused) {
  for (const auto frontend : kSources)
    EXPECT_THAT(ask(frontend, programIn(frontend, kCallees[0])),
                testing::AllOf(HasSubstr("error: "), HasSubstr("lib:geo")))
        << static_cast<int>(frontend);
}

TEST_F(MeshModulesTest, ARevokedModuleIsRefused) {
  add("geo.vql", kCallees[0].source);
  add("top.icn",
      "import \"lib:geo\" (inc)\nprocedure up(n) inc(n) end\nup(1)\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:geo"));
  const auto geo = *id_;
  ASSERT_NO_FATAL_FAILURE(file("lib:top"));
  const auto program = std::string{"import \"lib:top\" (up)\nup(41)\n"};
  EXPECT_EQ(ask(Frontend::Vicon, program), "42");
  // An agent runs in contexts of its own, which refuse it too.
  const std::string agent{"module app:ask\nimport lib:top (up \"Int -> Int\")\n"
                          "agent Ask {\n  var got: Int := 0\n"
                          "  on Initialize { got := up(41) }\n}\n"};
  EXPECT_EQ(ask(Frontend::Vagent, agent), "got=42");

  const auto signer = xanadu::identity::StandardCryptoEngine::generate();
  ASSERT_TRUE(signer);
  auto revoked =
      std::make_shared<abi::RevocationList>(std::vector{signer->publicKey()});
  const auto withdrawn = abi::signRevocation(
      *signer, {.id           = geo,
                .reason       = abi::ModuleRevocationReason::Withdrawn,
                .supersededBy = {},
                .sequence     = 1,
                .signer       = {},
                .signature    = {}});
  ASSERT_TRUE(withdrawn);
  ASSERT_TRUE(revoked->add(*withdrawn));
  const auto refused = ask(Frontend::Vicon, program, kJobBudget,
                           xanadu::frontend_runner::sourceRoutes(revoked));
  EXPECT_THAT(refused, HasSubstr("revoked"));
  EXPECT_THAT(ask(Frontend::Vagent, agent, kJobBudget,
                  xanadu::frontend_runner::sourceRoutes(revoked)),
              HasSubstr("error: "));
}

TEST_F(MeshModulesTest, TheJobsBudgetStopsARunawayCallee) {
  add("loop.icn", "procedure spin(n) while 1 = 1 do n end\n1\n");
  add("grow.pl", "grow(X, Y) :- Z is X + 1, grow(Z, Y).\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:loop"));
  ASSERT_NO_FATAL_FAILURE(file("lib:grow"));
  auto small      = kJobBudget;
  small.maxCycles = 200'000;
  EXPECT_THAT(
      ask(Frontend::Vquery, "import \"lib:loop\" (spin); spin(1)", small),
      HasSubstr("error: "));
  EXPECT_THAT(
      ask(Frontend::Vquery, "import \"lib:grow\" (grow); grow(1, _)", small),
      HasSubstr("error: "));
}

} // namespace
} // namespace zigzag::vortex::mesh
