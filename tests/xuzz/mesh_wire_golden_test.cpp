/**
 * @file mesh_wire_golden_test.cpp
 * @brief Sealed artifacts, job encodings and source result graphs are byte
 *        for byte what they were before the source front ends left the mesh
 *        core (design/vortex-module-abi.md PR-6, OAF-6).
 *
 * The expected strings were captured from the code before the move. A change
 * here is a wire change, which PR-6 does not make.
 */
#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_jobs.hpp"

namespace zigzag::vortex::mesh {
namespace {

constexpr EvaluationBudget budget{1'000'000, 100'000, 100, 1'000'000};

std::string hex(std::string_view bytes) {
  std::string out;
  char digits[3];
  for (const unsigned char c : bytes) {
    std::snprintf(digits, sizeof digits, "%02x", c);
    out += digits;
  }
  return out;
}

VortexProgram addition() {
  return {.cells        = {{},
                           {},
                           {CellValue{std::int64_t{20}}, {}},
                           {CellValue{std::int64_t{22}}, {}},
                           {}},
          .instructions = {{0, OpcodeKind::Add, {2, 3}, {4}, 1},
                           {1, OpcodeKind::Halt, {}, {}, {}}},
          .entry        = 0,
          .outputs      = {{4}}};
}

// Every literal tag, a link, a control target and a dereferenced output.
VortexProgram everyTag() {
  auto program = addition();
  program.cells.push_back({VortexReference{0}, {}});
  program.cells.push_back(
      {CellValue{std::string("answer")}, {{"d.answer", 4}}});
  program.cells.push_back({CellValue{true}, {}});
  program.cells.push_back({CellValue{1.5}, {{"d.half", 2, DimVector::NEG}}});
  program.cells.push_back({VortexDimension{"d.x"}, {}});
  program.cells.push_back({});
  program.instructions.push_back({10, OpcodeKind::Jump, {5}, {}, {}});
  program.entry   = 10;
  program.outputs = {{4}, {6}, {5, true}};
  return program;
}

// A canonical dump of a result graph: cells by first-visit order, so the
// dump depends on the graph's shape and values, not on arena numbering.
std::string dumpGraph(const ArenaManifold &arena, CellRef root) {
  std::unordered_map<CellRef, std::size_t> ids;
  std::vector<CellRef> order;
  const auto id = [&](CellRef cell) {
    const auto [found, inserted] = ids.emplace(cell, order.size());
    if (inserted) order.push_back(cell);
    return found->second;
  };
  id(root);
  std::string out;
  for (std::size_t at = 0; at < order.size(); ++at) {
    const auto cell = order[at];
    out += std::to_string(at) + ":k" +
           std::to_string(static_cast<int>(arena.valueKindOf(cell)));
    if (const auto number = arena.asInt64(cell))
      out += ":i" + std::to_string(*number);
    out += ":t" + arena.textOf(cell);
    // A cell older than the result root is genesis or base: its own links
    // belong to the runtime, which other cards change, not to the result.
    if (cell < root) {
      out += ":g\n";
      continue;
    }
    if (const auto target = arena.handleTarget(cell))
      out += ":h" + std::to_string(id(*target));
    for (const auto &edge : arena.dimensionsOf(cell))
      if (edge.pos != noCell)
        out +=
            " +" + arena.textOf(edge.dim) + ">" + std::to_string(id(edge.pos));
    out += '\n';
  }
  return out;
}

// A C++ literal of the actual value, so a mismatch prints what to paste.
std::string literal(std::string_view bytes) {
  std::string out = "\"";
  char digits[5];
  for (const unsigned char c : bytes) {
    if (c == '\n') {
      out += "\\n\"\n\"";
    } else if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c < 0x20 || c >= 0x7f) {
      std::snprintf(digits, sizeof digits, "\\%03o", c);
      out += digits;
    } else
      out += static_cast<char>(c);
  }
  return out + "\"";
}

void expectGolden(const std::vector<std::string> &actual,
                  const std::vector<std::string_view> &expected) {
  EXPECT_EQ(actual.size(), expected.size());
  for (std::size_t at = 0; at < actual.size(); ++at)
    if (at >= expected.size() || actual[at] != expected[at])
      ADD_FAILURE() << "GOLDEN[" << at << "]=" << literal(actual[at])
                    << "\nEND";
}

const std::vector<std::string_view> kArtifacts{
    "64343a626f64793331313a64353a63656c6c736c64353a6c696e6b736c65353a76616c7565"
    "6c353a656d707479656564353a6c696e6b736c65353a76616c75656c353a656d7074796565"
    "64353a6c696e6b736c65353a76616c75656c333a696e7469323065656564353a6c696e6b73"
    "6c65353a76616c75656c333a696e7469323265656564353a6c696e6b736c65353a76616c75"
    "656c353a656d707479656565353a656e74727969306531323a696e737472756374696f6e73"
    "6c64343a63656c6c693065363a696e707574736c69326569336565343a6e6578746c693165"
    "65363a6f70636f6465693065373a6f7574707574736c693465656564343a63656c6c693165"
    "363a696e707574736c65343a6e6578746c65363a6f70636f646569323665373a6f75747075"
    "74736c656565373a6f7574707574736c6c693465693065656565363a666f726d617432363a"
    "78616e6164752d766f727465782d696e737472756374696f6e73363a73686132353636343a"
    "30653834663930636337646331663938653633306130656537363265623137646638326365"
    "366238643036643630383532616463316665633865373436393536373a76657273696f6e69"
    "316565",
    "64343a626f64793632393a64353a63656c6c736c64353a6c696e6b736c65353a76616c7565"
    "6c353a656d707479656564353a6c696e6b736c65353a76616c75656c353a656d7074796565"
    "64353a6c696e6b736c65353a76616c75656c333a696e7469323065656564353a6c696e6b73"
    "6c65353a76616c75656c333a696e7469323265656564353a6c696e6b736c65353a76616c75"
    "656c353a656d707479656564353a6c696e6b736c65353a76616c75656c393a726566657265"
    "6e6365693065656564353a6c696e6b736c6c383a642e616e73776572693465693165656535"
    "3a76616c75656c343a74657874363a616e73776572656564353a6c696e6b736c65353a7661"
    "6c75656c343a626f6f6c693165656564353a6c696e6b736c6c363a642e68616c6669326569"
    "2d31656565353a76616c75656c363a646f75626c6531393a34363039343334323138363133"
    "373032363536656564353a6c696e6b736c65353a76616c75656c393a64696d656e73696f6e"
    "333a642e78656564353a6c696e6b736c65353a76616c75656c353a656d707479656565353a"
    "656e7472796931306531323a696e737472756374696f6e736c64343a63656c6c693065363a"
    "696e707574736c69326569336565343a6e6578746c69316565363a6f70636f646569306537"
    "3a6f7574707574736c693465656564343a63656c6c693165363a696e707574736c65343a6e"
    "6578746c65363a6f70636f646569323665373a6f7574707574736c656564343a63656c6c69"
    "313065363a696e707574736c69356565343a6e6578746c65363a6f70636f64656932326537"
    "3a6f7574707574736c656565373a6f7574707574736c6c693465693065656c693665693065"
    "656c693565693165656565363a666f726d617432363a78616e6164752d766f727465782d69"
    "6e737472756374696f6e73363a73686132353636343a316530306435363262376332663938"
    "38353064306533393939323965303735393537633936393061316136316232333237363863"
    "616632653436363537313537373a76657273696f6e69316565",
};
const std::vector<std::string_view> kJobs{
    "0661036c399aa0b92cd5152ced8074d7a4750a5b",
    "64343a62617365303a363a62756467657464353a63656c6c73363a313030303030363a6379"
    "636c6573373a31303030303030363a6f7574707574373a31303030303030393a736f6c7574"
    "696f6e73333a31303065383a66726f6e74656e64313a30363a706172656e74313a30373a70"
    "726f6772616d34303a30363631303336633339396161306239326364353135326365643830"
    "373464376134373530613562393a72657175657374657264363a617574686f7234303a4141"
    "41414141414141414141414141414141414141414141414141414141414141414141414141"
    "41363a64657669636536343a62626262626262626262626262626262626262626262626262"
    "62626262626262626262626262626262626262626262626262626262626262626262626262"
    "6262353a65706f6368313a3765373a76657273696f6e69316565",
    "2952edf989c2ce013ed0ea9ffc836f341b32d49f421cb2e9df2e89a3c8e5b654",
    "64343a62617365303a363a62756467657464353a63656c6c73363a313030303030363a6379"
    "636c6573373a31303030303030363a6f7574707574373a31303030303030393a736f6c7574"
    "696f6e73333a31303065383a66726f6e74656e64313a31363a706172656e74313a30373a70"
    "726f6772616d34303a30363631303336633339396161306239326364353135326365643830"
    "373464376134373530613562393a72657175657374657264363a617574686f7234303a4141"
    "41414141414141414141414141414141414141414141414141414141414141414141414141"
    "41363a64657669636536343a62626262626262626262626262626262626262626262626262"
    "62626262626262626262626262626262626262626262626262626262626262626262626262"
    "6262353a65706f6368313a3765373a76657273696f6e69316565",
    "fb39190b01537ea5f67bfeaf2308921d32b03bec16d32c12e4545846acbd650f",
    "64343a62617365303a363a62756467657464353a63656c6c73363a313030303030363a6379"
    "636c6573373a31303030303030363a6f7574707574373a31303030303030393a736f6c7574"
    "696f6e73333a31303065383a66726f6e74656e64313a32363a706172656e74313a30373a70"
    "726f6772616d34303a30363631303336633339396161306239326364353135326365643830"
    "373464376134373530613562393a72657175657374657264363a617574686f7234303a4141"
    "41414141414141414141414141414141414141414141414141414141414141414141414141"
    "41363a64657669636536343a62626262626262626262626262626262626262626262626262"
    "62626262626262626262626262626262626262626262626262626262626262626262626262"
    "6262353a65706f6368313a3765373a76657273696f6e69316565",
    "23ae876390099b4a4894c3c5e31054a0cb143c54685e66441a52175d3ee8722f",
    "64343a62617365303a363a62756467657464353a63656c6c73363a313030303030363a6379"
    "636c6573373a31303030303030363a6f7574707574373a31303030303030393a736f6c7574"
    "696f6e73333a31303065383a66726f6e74656e64313a33363a706172656e74313a30373a70"
    "726f6772616d34303a30363631303336633339396161306239326364353135326365643830"
    "373464376134373530613562393a72657175657374657264363a617574686f7234303a4141"
    "41414141414141414141414141414141414141414141414141414141414141414141414141"
    "41363a64657669636536343a62626262626262626262626262626262626262626262626262"
    "62626262626262626262626262626262626262626262626262626262626262626262626262"
    "6262353a65706f6368313a3765373a76657273696f6e69316565",
    "00b70d6a2cadb6b843467ff57e938959cf4c319fb15916d47ac842c291620c90",
    "64343a62617365303a363a62756467657464353a63656c6c73363a313030303030363a6379"
    "636c6573373a31303030303030363a6f7574707574373a31303030303030393a736f6c7574"
    "696f6e73333a31303065383a66726f6e74656e64313a34363a706172656e74313a30373a70"
    "726f6772616d34303a30363631303336633339396161306239326364353135326365643830"
    "373464376134373530613562393a72657175657374657264363a617574686f7234303a4141"
    "41414141414141414141414141414141414141414141414141414141414141414141414141"
    "41363a64657669636536343a62626262626262626262626262626262626262626262626262"
    "62626262626262626262626262626262626262626262626262626262626262626262626262"
    "6262353a65706f6368313a3765373a76657273696f6e69316565",
    "aae09d854da691d0b576f2b1734e613be80ebc980cef3ee7cf8418e3a96962f9",
    "64343a6261736534303a303636313033366333393961613062393263643531353263656438"
    "30373464376134373530613562363a62756467657464353a63656c6c73313a36363a637963"
    "6c6573313a35363a6f7574707574313a38393a736f6c7574696f6e73313a3765383a66726f"
    "6e74656e64313a31363a706172656e74313a30373a70726f6772616d34303a303636313033"
    "36633339396161306239326364353135326365643830373464376134373530613562393a72"
    "657175657374657264363a617574686f7234303a4141414141414141414141414141414141"
    "4141414141414141414141414141414141414141414141363a64657669636536343a626262"
    "62626262626262626262626262626262626262626262626262626262626262626262626262"
    "626262626262626262626262626262626262626262626262353a65706f6368313a3765373a"
    "76657273696f6e69316565",
    "dc2e7e8bb9d6d617562b87d54e774a12c56c19e2b03d9084d36171744a98835b",
};
const std::vector<std::string_view> kGraphs{
    "0:k0:tmesh:result/v2 +d.mesh.items>1 +d.mesh.count>2\n"
    "1:k0:t +d.mesh.items>3 +d.mesh.value>4\n"
    "2:k3:i3:t\n"
    "3:k0:t +d.mesh.items>5 +d.mesh.value>6\n"
    "4:k4:t:h7 +d.mesh.relocation>8\n"
    "5:k0:t +d.mesh.value>9\n"
    "6:k4:t:h10 +d.mesh.relocation>11\n"
    "7:k3:i42:t\n"
    "8:k0:tcell\n"
    "9:k4:t:h12 +d.mesh.relocation>13\n"
    "10:k0:tanswer +d.answer>7\n"
    "11:k0:tcell\n"
    "12:k0:t +d.spin>14 +d.grab>15\n"
    "13:k0:tcell\n"
    "14:k0:t\n"
    "15:k4:t:h16 +d.step>17\n"
    "16:k3:i20:t +d.half>18\n"
    "17:k4:t:h19\n"
    "18:k1:t\n"
    "19:k3:i22:t\n"
    "",
    "0:k0:tmesh:result/v2 +d.mesh.axes>1 +d.mesh.items>2 +d.mesh.count>3\n"
    "1:k0:t +d.mesh.axis>4 +d.mesh.direction>5 +d.mesh.extent>6\n"
    "2:k0:t +d.mesh.value>7\n"
    "3:k3:i1:t\n"
    "4:k0:td.step:g\n"
    "5:k2:t\n"
    "6:k3:i3:t\n"
    "7:k4:t:h8 +d.mesh.relocation>9\n"
    "8:k3:i1:t +d.step>10\n"
    "9:k0:tcell\n"
    "10:k3:i2:t +d.step>11\n"
    "11:k3:i3:t\n"
    "",
    "0:k0:tmesh:result/v2 +d.mesh.items>1 +d.mesh.count>2\n"
    "1:k0:t +d.mesh.value>3\n"
    "2:k3:i1:t\n"
    "3:k4:t:h4 +d.mesh.relocation>5\n"
    "4:k0:tvpl:enclosed +d.mesh.enclosed>6\n"
    "5:k0:tcell\n"
    "6:k0:tvpl:view +d.mesh.axes>7 +d.mesh.value>8\n"
    "7:k0:t +d.mesh.axis>9 +d.mesh.direction>10 +d.mesh.extent>11\n"
    "8:k4:t:h12 +d.mesh.relocation>13\n"
    "9:k0:td.1 +d.dims>14\n"
    "10:k2:t\n"
    "11:k3:i3:t\n"
    "12:k3:i1:t +d.1>15\n"
    "13:k0:tcell\n"
    "14:k0:td.enclosure\n"
    "15:k3:i2:t +d.1>16\n"
    "16:k3:i3:t\n"
    "",
    "0:k0:tmesh:result/v2 +d.mesh.items>1 +d.mesh.count>2\n"
    "1:k0:t +d.mesh.value>3\n"
    "2:k3:i1:t\n"
    "3:k4:t:h4 +d.mesh.relocation>5\n"
    "4:k3:i3:t\n"
    "5:k0:tcell\n"
    "",
    "0:k0:tmesh:result/v2 +d.mesh.items>1 +d.mesh.count>2\n"
    "1:k0:t +d.mesh.value>3\n"
    "2:k3:i1:t\n"
    "3:k4:t:h4 +d.mesh.relocation>5\n"
    "4:k3:i7:t\n"
    "5:k0:tcell\n"
    "",
    "0:k0:tmesh:result/v2 +d.mesh.items>1 +d.mesh.count>2\n"
    "1:k0:t +d.mesh.value>3\n"
    "2:k3:i1:t\n"
    "3:k4:t:h4 +d.mesh.relocation>5\n"
    "4:k0:tsolution +d.mesh.items>6\n"
    "5:k0:tcell\n"
    "6:k0:t +d.mesh.items>7 +d.mesh.value>8\n"
    "7:k0:t +d.mesh.value>9\n"
    "8:k4:t:h10 +d.mesh.relocation>11\n"
    "9:k4:t:h12 +d.mesh.relocation>13\n"
    "10:k0:tX +d.mesh.value>14\n"
    "11:k0:tcell\n"
    "12:k0:tY +d.mesh.value>15\n"
    "13:k0:tcell\n"
    "14:k4:t:h16 +d.mesh.relocation>17\n"
    "15:k4:t:h18 +d.mesh.relocation>19\n"
    "16:k0:tf +d.mesh.arguments>20\n"
    "17:k0:tcell\n"
    "18:k0:tg +d.mesh.arguments>21\n"
    "19:k0:tcell\n"
    "20:k0:t +d.mesh.value>22\n"
    "21:k0:t +d.mesh.value>23\n"
    "22:k4:t:h24 +d.mesh.relocation>25\n"
    "23:k4:t:h26 +d.mesh.relocation>27\n"
    "24:k3:i1:t\n"
    "25:k0:tcell\n"
    "26:k0:ta\n"
    "27:k0:tcell\n"
    "",
};

TEST(MeshWireGoldenTest, SealedArtifactBytesAreUnchanged) {
  const auto plain = sealVortexProgram(addition());
  ASSERT_TRUE(plain) << plain.error();
  const auto tagged = sealVortexProgram(everyTag());
  ASSERT_TRUE(tagged) << tagged.error();
  expectGolden({hex(*plain), hex(*tagged)}, kArtifacts);
}

TEST(MeshWireGoldenTest, JobEncodingsAndHashesAreUnchanged) {
  const auto root   = test_support::scratchDir("mesh-wire-golden");
  const auto sealed = sealVortexProgram(addition());
  ASSERT_TRUE(sealed) << sealed.error();
  const auto seed = publishProgram(*sealed, root);
  ASSERT_TRUE(seed) << seed.error();
  std::vector<std::string> actual{seed->torrent.hash.hex()};
  const NodeId requester{std::string(40, 'A'), std::string(64, 'b'), 7};
  for (const auto frontend : {Frontend::Vortex, Frontend::Vpl, Frontend::Vquery,
                              Frontend::Vprolog, Frontend::Vlace}) {
    const ImmutableJob job{.program   = seed->torrent.hash,
                           .frontend  = frontend,
                           .base      = {},
                           .parent    = {},
                           .budget    = budget,
                           .requester = requester};
    const auto bytes = encodeJob(job);
    actual.push_back(hex(bytes));
    actual.push_back(jobHash(job));
    const auto decoded = decodeJob(bytes);
    ASSERT_TRUE(decoded) << decoded.error();
    EXPECT_EQ(encodeJob(*decoded), bytes);
  }
  const ImmutableJob based{.program   = seed->torrent.hash,
                           .frontend  = Frontend::Vpl,
                           .base      = seed->torrent.hash,
                           .parent    = {},
                           .budget    = {5, 6, 7, 8},
                           .requester = requester};
  actual.push_back(hex(encodeJob(based)));
  actual.push_back(jobHash(based));
  std::filesystem::remove_all(root);
  expectGolden(actual, kJobs);
}

TEST(MeshWireGoldenTest, SourceResultGraphsAreUnchanged) {
  const auto sealed = sealVortexProgram(everyTag());
  ASSERT_TRUE(sealed) << sealed.error();
  const std::vector<std::pair<Frontend, std::string>> samples{
      {Frontend::Vortex, *sealed},
      {Frontend::Vpl, "1 2 3"},
      {Frontend::Vpl, "⊂ 3 ⍳ d.1"},
      {Frontend::Vlace, "1 + 2"},
      {Frontend::Vquery, "def pure id($value: Int): Int := $value; id(7)"},
      {Frontend::Vprolog, "pair(f(1), g(a)). ?- pair(X, Y)."}};
  std::vector<std::string> actual;
  for (const auto &[frontend, source] : samples) {
    const auto result =
        xanadu::frontend_runner::evaluate(frontend, source, budget);
    ASSERT_TRUE(result) << static_cast<int>(frontend) << ": " << result.error();
    actual.push_back(dumpGraph(result->context->arena, result->root));
  }
  expectGolden(actual, kGraphs);
}

} // namespace
} // namespace zigzag::vortex::mesh
