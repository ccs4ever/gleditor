// The compiler written in VAgent as the programs use it: vortexc, vortex and
// every runner get a VAgent module from it (ModuleHost), and the lineage runner
// an agent (runLocally). C++ compiles only what it does not take yet.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "../support/vagent_compilers.hpp"
#include "common/xanadu/module_host.hpp"
#include "common/xanadu/vagent/self_compiler.hpp"
#include "common/xanadu/vortex/module_loader.hpp"

namespace {

namespace fs     = std::filesystem;
namespace vagent = xanadu::vagent;
using testing::Contains;
using testing::HasSubstr;
using testing::IsSupersetOf;

std::vector<std::string> defsOf(const vagent::LoweredImage &image) {
  std::vector<std::string> out;
  for (const auto &[name, head] : image.methods) out.push_back(name);
  return out;
}

/// One compiler for all the tests, as a process has one for its modules: each
/// source has to compile whatever came before it.
vagent::SelfCompiler &compiler() {
  static vagent::SelfCompiler made;
  return made;
}

TEST(VagentSelfCompilerTest, CompilesOneSourceAfterAnother) {
  const auto first = compiler().compile("module lib:one\nagent One {\n"
                                        "  def inc(n: Int): Int { n + 1 }\n"
                                        "  def name(): Str { \"one\" }\n}\n");
  ASSERT_TRUE(first) << first.error().front();
  EXPECT_EQ(first->path, "lib:one");
  EXPECT_THAT(defsOf(*first), IsSupersetOf({"inc", "name"}));
  const auto second = compiler().compile("module lib:two\nagent Two {\n"
                                         "  var at: Int := 3\n"
                                         "  event Go {}\n"
                                         "  on Go { at := at + 1 }\n"
                                         "  def inc(n: Int): Int { n + 2 }\n"
                                         "}\n");
  ASSERT_TRUE(second) << second.error().front();
  EXPECT_EQ(second->path, "lib:two");
  EXPECT_THAT(defsOf(*second), Contains("inc"));
}

TEST(VagentSelfCompilerTest, SaysWhereASourceIsWrongAndGoesOn) {
  const auto wrong = compiler().compile(
      "module lib:bad\nagent Bad {\n  def f(): Int { nowhere }\n}\n");
  ASSERT_FALSE(wrong);
  EXPECT_THAT(wrong.error().front(),
              testing::AllOf(testing::StartsWith("3:"), HasSubstr("nowhere")));
  EXPECT_TRUE(compiler().compile(
      "module lib:good\nagent Good {\n  def f(): Int { 1 }\n}\n"));
}

/// checker.vagent lets these through.
TEST(VagentSelfCompilerTest, RefusesWhatTheFrontEndFindsWrong) {
  for (const auto *const source :
       {"agent A {\n  def go(n: Int): Int { match n with { 0 => { 1 } } }\n}\n",
        "agent A {\n  var m: Map<Float, Int> := {}\n}\n",
        "agent A {\n  def run(n: Int): Int { n }\n}\n"}) {
    const auto made = compiler().compile(source);
    ASSERT_FALSE(made) << source;
    EXPECT_THAT(made.error().front(), testing::StartsWith("2:")) << source;
  }
}

/// Of the samples, it refuses what C++ leaves without code too, and the parts
/// of an agent that it does not take yet.
TEST(VagentSelfCompilerTest, CompilesTheSamplesThatHaveCode) {
  std::vector<std::string> missing;
  std::size_t both = 0;
  for (const auto &entry : fs::directory_iterator("tests/samples/vagent")) {
    if (entry.path().extension() != ".vagent") continue;
    std::ifstream file(entry.path());
    const std::string source{std::istreambuf_iterator<char>{file}, {}};
    zigzag::vortex::WorkerContext cpp;
    if (!test_support::vagentImage(test_support::VagentCompiler::Cpp, source,
                                   cpp.core, cpp.vm, nullptr))
      continue;
    if (compiler().compile(source))
      ++both;
    else
      missing.push_back(entry.path().stem().string());
  }
  EXPECT_GE(both, 10U);
  EXPECT_THAT(missing,
              testing::UnorderedElementsAre("mini_18", "mini_19", "mini_20"));
}

class VagentInModuleHostTest : public testing::Test {
protected:
  void SetUp() override {
    folder_ =
        fs::temp_directory_path() /
        std::format(
            "vagent-self-{}",
            testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::create_directories(folder_);
    auto opened = xanadu::ModuleHost::open({}, {});
    ASSERT_TRUE(opened) << opened.error();
    host_ = std::move(*opened);
  }

  void add(const std::string_view name, const std::string_view text) {
    std::ofstream(folder_ / name) << text;
  }

  /// Provides the module in @p name; its path, or what is wrong.
  std::string provide(const std::string_view name) {
    auto made = host_->provideFile(folder_ / name);
    return made ? *made : "error: " + made.error();
  }

  const xanadu::ProvidedModule &module(const std::string &path) {
    return host_->provided().at(path);
  }

  fs::path folder_;
  std::unique_ptr<xanadu::ModuleHost> host_;
};

TEST_F(VagentInModuleHostTest, TheCompilerWrittenInVagentMakesTheModules) {
  add("low.vql", "def pure inc($a: Int): Int := $a + 1;");
  add("mid.vagent", "module lib:mid\nimport lib:low (inc)\nagent Mid {\n"
                    "  def two(n: Int): Int { inc(inc(n)) }\n}\n");
  add("top.vagent", "module lib:top\nimport lib:mid (two)\nagent Top {\n"
                    "  def up(n: Int): Int { two(n) + 1 }\n}\n");
  EXPECT_EQ(provide("top.vagent"), "lib:top");
  EXPECT_TRUE(module("lib:mid").inVagent);
  EXPECT_TRUE(module("lib:top").inVagent);
  EXPECT_FALSE(module("lib:low").inVagent);
}

/// A skill is not taken yet, so C++ compiles the module as it did.
TEST_F(VagentInModuleHostTest, WhatItDoesNotTakeYetIsCompiledByCpp) {
  add("skilled.vagent", "module lib:skilled\n"
                        "skill Counting {\n  var n: Int := 0\n"
                        "  def more(): Int { 1 }\n}\n"
                        "agent Skilled {\n  uses Counting\n"
                        "  def inc(n: Int): Int { n + 1 }\n}\n");
  EXPECT_EQ(provide("skilled.vagent"), "lib:skilled");
  EXPECT_FALSE(module("lib:skilled").inVagent);
}

TEST_F(VagentInModuleHostTest, AFaultIsToldWithItsPlace) {
  add("bad.vagent", "module lib:bad\nagent Bad {\n"
                    "  def f(): Int { nowhere }\n}\n");
  EXPECT_THAT(provide("bad.vagent"),
              testing::AllOf(HasSubstr("bad.vagent"), HasSubstr("3:20"),
                             HasSubstr("nowhere")));
  add("other.vagent", "module lib:named\nagent A { def f(): Int { 1 } }\n");
  auto made = host_->provideFile(folder_ / "other.vagent", "lib:asked");
  ASSERT_FALSE(made);
  EXPECT_THAT(made.error(), HasSubstr("it is `module lib:named`"));
}

} // namespace
