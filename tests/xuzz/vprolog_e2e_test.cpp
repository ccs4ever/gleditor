/**
 * @file vprolog_e2e_test.cpp
 * @brief End-to-end tests for the vprolog CLI binary runner and REPL.
 */
#include <gtest/gtest.h>

#include "../support/scratch_dir.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

struct ProcessResult {
  int exitCode{0};
  std::string output;
};

ProcessResult runProcess(const std::string &cmd) {
  std::string fullCmd = cmd + " 2>&1";
  FILE *pipe          = popen(fullCmd.c_str(), "r");
  if (!pipe) {
    return {-1, "Failed to popen: " + cmd};
  }
  char buffer[512];
  std::string output;
  while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
    output += buffer;
  }
  int status = pclose(pipe);
  int code   = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return {code, output};
}

std::string vprologBin() {
  if (fs::exists("build/vprolog")) {
    return "build/vprolog";
  }
  if (fs::exists("./build/vprolog")) {
    return "./build/vprolog";
  }
  return "vprolog";
}

TEST(VPrologE2ETest, HelpFlag) {
  std::string bin = vprologBin();
  auto res        = runProcess(bin + " --help");
  EXPECT_EQ(res.exitCode, 0);
  EXPECT_NE(res.output.find("Usage: vprolog"), std::string::npos);
  EXPECT_NE(res.output.find("Hyperstructural Logic Engine"), std::string::npos);
}

TEST(VPrologE2ETest, ArithmeticEvaluation) {
  std::string bin = vprologBin();
  auto res        = runProcess(bin + " --headless -e 'X is 10 + 32.'");
  EXPECT_EQ(res.exitCode, 0);
  EXPECT_NE(res.output.find("X = 42."), std::string::npos);

  auto resMul = runProcess(bin + " --headless -e 'X is 7 * 6.'");
  EXPECT_EQ(resMul.exitCode, 0);
  EXPECT_NE(resMul.output.find("X = 42."), std::string::npos);
}

TEST(VPrologE2ETest, AppendConcatenationAndSplitting) {
  std::string bin = vprologBin();

  // Concatenation
  auto resConcat =
      runProcess(bin + " --headless -e 'append([a, b], [c], Out).'");
  EXPECT_EQ(resConcat.exitCode, 0);
  EXPECT_NE(resConcat.output.find("Out = [a, b, c]."), std::string::npos);

  // Reversible splitting
  auto resSplit = runProcess(bin + " --headless -e 'append(X, Y, [1, 2]).'");
  EXPECT_EQ(resSplit.exitCode, 0);
  EXPECT_NE(resSplit.output.find("X = [], Y = [1, 2]"), std::string::npos);
  EXPECT_NE(resSplit.output.find("X = [1], Y = [2]"), std::string::npos);
  EXPECT_NE(resSplit.output.find("X = [1, 2], Y = []"), std::string::npos);
}

TEST(VPrologE2ETest, ConsultSourceFileAndRecursion) {
  std::string bin = vprologBin();

  fs::path tempPl = test_support::scratchRoot() / "vprolog_family_test.pl";
  {
    std::ofstream ofs(tempPl);
    ofs << "parent(pam, bob).\n"
        << "parent(bob, ann).\n"
        << "parent(bob, pat).\n"
        << "ancestor(X, Y) :- parent(X, Y).\n"
        << "ancestor(X, Y) :- parent(X, Z), ancestor(Z, Y).\n";
  }

  auto res = runProcess(bin + " --headless " + tempPl.string() +
                        " -e 'ancestor(pam, X).'");
  fs::remove(tempPl);

  EXPECT_EQ(res.exitCode, 0);
  EXPECT_NE(res.output.find("X = bob"), std::string::npos);
  EXPECT_NE(res.output.find("X = ann"), std::string::npos);
  EXPECT_NE(res.output.find("X = pat"), std::string::npos);
}

TEST(VPrologE2ETest, QueryFailureExitsFalse) {
  std::string bin = vprologBin();
  auto res = runProcess(bin + " --headless -e 'append([1], [2], [99]).'");
  EXPECT_NE(res.exitCode, 0);
  EXPECT_NE(res.output.find("false."), std::string::npos);
}

TEST(VPrologE2ETest, GridVisualizer) {
  std::string bin = vprologBin();

  fs::path tempPl = test_support::scratchRoot() / "vprolog_grid_test.pl";
  {
    std::ofstream ofs(tempPl);
    ofs << "edge(a, b).\n"
        << "edge(b, c).\n";
  }

  auto res = runProcess(bin + " --headless " + tempPl.string() +
                        " -e 'edge(a, X).' --grid");
  fs::remove(tempPl);

  EXPECT_EQ(res.exitCode, 0);
  EXPECT_NE(res.output.find("X = b."), std::string::npos);
  // Grid should include cell connection topology
  EXPECT_NE(res.output.find("Cell Connection View"), std::string::npos);
  EXPECT_NE(res.output.find("Cell Link Topology Roster"), std::string::npos);
}

TEST(VPrologE2ETest, ListingFlag) {
  std::string bin = vprologBin();

  fs::path tempPl = test_support::scratchRoot() / "vprolog_listing_test.pl";
  {
    std::ofstream ofs(tempPl);
    ofs << "likes(john, pizza).\n"
        << "likes(mary, sushi).\n";
  }

  auto res = runProcess(bin + " --headless " + tempPl.string() +
                        " --listing -e 'true.'");
  fs::remove(tempPl);

  EXPECT_EQ(res.exitCode, 0);
  EXPECT_NE(res.output.find("likes(john, pizza)."), std::string::npos);
  EXPECT_NE(res.output.find("likes(mary, sushi)."), std::string::npos);
}

TEST(VPrologE2ETest, SavedClausesReadBackAsTheyWere) {
  const auto source = test_support::scratchRoot() / "vprolog_save_source.pl";
  const auto input  = test_support::scratchRoot() / "vprolog_save_input.txt";
  const auto saved  = test_support::scratchRoot() / "vprolog_saved.pl";
  fs::remove(saved);
  std::ofstream{source} << "said('don''t', \"a \\\"b\\\"\").\n"
                        << "holds((a = b) = c, 1.0, 2 - (3 - 4)).\n"
                        << "either(X) :- (X = 1 ; X = 2), \\+ X = 1.\n";
  std::ofstream{input} << ":save " << saved.string() << "\n";
  const auto run = [&](const std::string &rest) {
    return runProcess(vprologBin() + " --headless " + rest);
  };
  EXPECT_EQ(run(source.string() + " < " + input.string()).exitCode, 0);
  const auto answer =
      run(saved.string() + " -e \"said('don''t', T), "
                           "holds((a = b) = C, F, N), float(F), N2 is N, "
                           "either(E).\"");
  const auto before = run(source.string() + " --listing -e true.");
  const auto after  = run(saved.string() + " --listing -e true.");
  for (const auto &file : {source, input, saved}) fs::remove(file);
  EXPECT_EQ(answer.exitCode, 0) << answer.output;
  EXPECT_TRUE(answer.output.contains("N2 = 3")) << answer.output;
  EXPECT_TRUE(answer.output.contains("E = 2")) << answer.output;
  EXPECT_TRUE(before.output.contains("said('don''t', \"a \"\"b\"\"\")."))
      << before.output;
  EXPECT_EQ(before.output.substr(before.output.find('\n')),
            after.output.substr(after.output.find('\n')));
}

TEST(VPrologE2ETest, AnAnswerIsWrittenAsAProgramWouldWriteIt) {
  const auto input = test_support::scratchRoot() / "vprolog_answers.txt";
  std::ofstream{input}
      << "?- X = 'two words', Y = \"a string\", Z = 'don''t', W = plain.\n"
      << "?- member(X, ['1', 1, \"1\", 1.0]).\n"
      << "?- X = (a :- b), Y = f(-1, a = b, [x | T]), Z = '+'.\n"
      << "?- X = [1, 2 | end], Y = {a}, Z = d.x, W = 'd.x'.\n"
      << "?- X = f(X).\n";
  const auto res = runProcess(vprologBin() + " --headless < " + input.string());
  fs::remove(input);
  EXPECT_EQ(res.exitCode, 0);
  for (const auto *const wanted :
       {"X = 'two words', Y = \"a string\", Z = 'don''t', W = plain.",
        "X = '1' ;\nX = 1 ;\nX = \"1\" ;\nX = 1.0.",
        "X = (a :- b), Y = f(-1, a = b, [x | T]), T = T, Z = '+'.",
        "X = [1, 2 | end], Y = {a}, Z = d.x, W = 'd.x'.", "X = <cyclic>."})
    EXPECT_TRUE(res.output.contains(wanted)) << wanted << "\n" << res.output;
}

// The writer recurses on terms in terms, so one too deep for it is shown by its
// plain text.
TEST(VPrologE2ETest, ADeepAnswerIsShown) {
  const auto source = test_support::scratchRoot() / "vprolog_deep.pl";
  std::ofstream{source} << "nest(0, 'a b') :- !.\n"
                        << "nest(N, s(T)) :- M is N - 1, nest(M, T).\n";
  const auto shown = [&](const std::string &depth) {
    return runProcess(vprologBin() + " --headless " + source.string() +
                      " -e \"nest(" + depth + ", T).\"");
  };
  const auto written = shown("900");
  const auto plain   = shown("1500");
  fs::remove(source);
  EXPECT_EQ(written.exitCode, 0);
  EXPECT_TRUE(written.output.contains("s('a b')"));
  EXPECT_EQ(plain.exitCode, 0);
  EXPECT_TRUE(plain.output.contains("s(a b)"));
}

TEST(VPrologE2ETest, IntrospectVortexStdLibE2E) {
  std::string bin = vprologBin();
  auto res        = runProcess(bin + " --headless -e 'vortex_function(M, F).'");
  EXPECT_EQ(res.exitCode, 0);
  EXPECT_NE(res.output.find("M = 'std:math', F = abs"), std::string::npos);
  EXPECT_NE(res.output.find("M = 'std:string', F = trim"), std::string::npos);
  EXPECT_NE(res.output.find("M = 'std:logic', F = unify"), std::string::npos);
}

TEST(VPrologE2ETest, IntrospectVortexHyperstructureE2E) {
  std::string bin = vprologBin();

  // Instructions along +d.spin
  auto resInst = runProcess(
      bin + " --headless -e \"vortex_instruction('std:math', clamp, S, L).\"");
  EXPECT_EQ(resInst.exitCode, 0);
  EXPECT_NE(resInst.output.find("S = 0, L = '#CLAMP_MAX'"), std::string::npos);
  EXPECT_NE(resInst.output.find("S = 1, L = '#CLAMP_MIN'"), std::string::npos);

  // Contracts along +/-d.contract
  auto resCont =
      runProcess(bin + " --headless -e \"vortex_contract('std:math', div, T, "
                       "L), cell_value(T, N).\"");
  EXPECT_EQ(resCont.exitCode, 0);
  EXPECT_NE(resCont.output.find("L = '#REQUIRE_NON_ZERO', N = precondition"),
            std::string::npos);

  // Parameter wings
  auto resParam = runProcess(bin + " --headless -e \"vortex_param('std:math', "
                                   "max, V, S, T), cell_value(V, W).\"");
  EXPECT_EQ(resParam.exitCode, 0);
  EXPECT_NE(resParam.output.find("W = input"), std::string::npos);
  EXPECT_NE(resParam.output.find("S = 0"), std::string::npos);
  EXPECT_NE(resParam.output.find("S = 1"), std::string::npos);
  EXPECT_NE(resParam.output.find("W = output"), std::string::npos);
}

TEST(VPrologE2ETest, CutPruningAlternatives) {
  std::string bin = vprologBin();

  fs::path tempPl = test_support::scratchRoot() / "vprolog_cut_test.pl";
  {
    std::ofstream ofs(tempPl);
    ofs << "max(X, Y, X) :- X >= Y, !.\n"
        << "max(X, Y, Y).\n"
        << "classify(X, negative) :- X < 0, !.\n"
        << "classify(X, zero) :- X =:= 0, !.\n"
        << "classify(X, positive).\n"
        << "different(X, X) :- !, fail.\n"
        << "different(X, Y).\n"
        << "p(X, Y) :- q(X), !, r(Y).\n"
        << "q(1).\n"
        << "q(2).\n"
        << "r(a).\n"
        << "r(b).\n";
  }

  // 1. max/3 - green cut
  auto resMax1 = runProcess(bin + " --headless " + tempPl.string() +
                            " -m 10 -e 'max(10, 5, M).'");
  EXPECT_EQ(resMax1.exitCode, 0);
  EXPECT_NE(resMax1.output.find("M = 10."), std::string::npos);
  EXPECT_EQ(resMax1.output.find("M = 5"), std::string::npos);

  auto resMax2 = runProcess(bin + " --headless " + tempPl.string() +
                            " -m 10 -e 'max(3, 5, M).'");
  EXPECT_EQ(resMax2.exitCode, 0);
  EXPECT_NE(resMax2.output.find("M = 5."), std::string::npos);

  // 2. classify/2 - red cut
  auto resNeg = runProcess(bin + " --headless " + tempPl.string() +
                           " -e 'classify(-42, C).'");
  EXPECT_EQ(resNeg.exitCode, 0);
  EXPECT_NE(resNeg.output.find("C = negative."), std::string::npos);

  auto resZero = runProcess(bin + " --headless " + tempPl.string() +
                            " -e 'classify(0, C).'");
  EXPECT_EQ(resZero.exitCode, 0);
  EXPECT_NE(resZero.output.find("C = zero."), std::string::npos);

  auto resPos = runProcess(bin + " --headless " + tempPl.string() +
                           " -e 'classify(100, C).'");
  EXPECT_EQ(resPos.exitCode, 0);
  EXPECT_NE(resPos.output.find("C = positive."), std::string::npos);

  // 3. different/2 - cut-fail
  auto resDiff1 = runProcess(bin + " --headless " + tempPl.string() +
                             " -e 'different(apple, orange).'");
  EXPECT_EQ(resDiff1.exitCode, 0);
  EXPECT_NE(resDiff1.output.find("true."), std::string::npos);

  auto resDiff2 = runProcess(bin + " --headless " + tempPl.string() +
                             " -e 'different(apple, apple).'");
  EXPECT_NE(resDiff2.exitCode, 0);
  EXPECT_NE(resDiff2.output.find("false."), std::string::npos);

  // 4. Backtracking choices after cut
  auto resChoices = runProcess(bin + " --headless " + tempPl.string() +
                               " -m 10 -e 'p(X, Y).'");
  EXPECT_EQ(resChoices.exitCode, 0);
  EXPECT_NE(resChoices.output.find("X = 1, Y = a"), std::string::npos);
  EXPECT_NE(resChoices.output.find("X = 1, Y = b"), std::string::npos);
  EXPECT_EQ(resChoices.output.find("X = 2"), std::string::npos);

  fs::remove(tempPl);
}

} // namespace
