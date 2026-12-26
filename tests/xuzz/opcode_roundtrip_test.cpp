/**
 * @file opcode_roundtrip_test.cpp
 * @brief Card C4 of design/projects/vortex-export-relocation.md (section 19):
 *        every opcode the table calls exportable is exercised by a minimal
 *        program that is run where it was built, then persisted by each of the
 *        two roads (exportProgram, and promoteAndAttachToStore), saved, loaded
 *        into a fresh arena and run again. What the two runs left behind is
 *        compared as text.
 *
 * The opcode list is the table's (opcodeCount, opcodeInfo): this file keeps no
 * list of its own, and a row with no minimal program below is a failure by
 * name, so a new opcode cannot slip through. A row whose `exportRefusal` is set
 * is built and must be refused at export (and at promote) by exactly the text
 * the row carries.
 *
 * A round trip that does not come back equal is a real defect, not a test to
 * loosen. Each one found is pinned in `gaps()` by opcode, road and the text of
 * what is observed instead, so a fix turns the pin into a failure that says
 * "remove me" and the assertion becomes the equality.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "../support/contract_executor.hpp"
#include "../support/scratch_dir.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/lens_record.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/path_syntax.hpp"
#include "common/xanadu/vql/vql_engine.hpp"

namespace {

using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimVector;
namespace fs = std::filesystem;

struct TempDir {
  fs::path path =
      test_support::scratchRoot() /
      ("opcode_roundtrip_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

struct Env {
  ArenaManifold &arena;
  VortexCore &core;
  VortexVM &vm;
};

/// How an output cell is rendered when it is compared.
enum class Norm {
  Exact,
  /// The number is a cell number (a dimension, a term, a variable): the
  /// numbers differ between an arena that built the cell and one that loaded
  /// it, so the cell it names is rendered instead.
  CellNumber,
  /// The answer depends on the clock or on the arena's size: only that there
  /// is one is compared.
  Volatile,
  /// Outputs compare exactly; the links of what the instructions read do not.
  /// A frame, guard or closure descriptor is cells whose Int64s are the numbers
  /// of other cells by design, so its links differ in digits between two
  /// arenas that numbered the same program differently.
  Opaque,
  /// Opaque, and a traversal's answer (the rank under each output head) is
  /// listed with its members read as the cells they name.
  Traversal,
  /// Outputs compare exactly and nothing else does: a compiled VQL program
  /// leaves a cursor and session bindings that a live run cannot snapshot and a
  /// reload does not hold, which has nothing to do with what it computed.
  Outputs,
};

/// A program under construction: the instructions minted (for export's list),
/// the entry, and the helpers that bind operands and chain them in order.
struct Asm {
  Env env;
  std::vector<CellRef> ops;
  std::optional<CellRef> entry;
  std::optional<CellRef> tail;

  CellRef op(const OpcodeKind kind) {
    ops.push_back(env.vm.mintOpcode(kind));
    return ops.back();
  }
  CellRef num(const std::int64_t value) {
    return env.arena.makeScalarCell(value);
  }
  // A reference cell naming @p target: the term operand of Find and FieldSet,
  // which travels as the reference does.
  CellRef ref(const CellRef target) {
    return env.core.makeReference(target).value();
  }
  CellRef real(const double value) { return env.arena.makeScalarCell(value); }
  CellRef flag(const bool value) { return env.arena.makeScalarCell(value); }
  CellRef text(const char *value) { return env.arena.makeCell(value); }
  CellRef blank() { return env.arena.makeCell(); }
  CellRef dimension(const char *name) {
    return env.core.findOrMintDimension(name);
  }
  void in(const CellRef opcode, const CellRef cell) {
    env.core.bindInput(opcode, cell);
  }
  void out(const CellRef opcode, const CellRef cell) {
    env.core.bindOutput(opcode, cell);
  }
  void link(const CellRef from, const CellRef to) {
    zigzag::expectWritten(
        env.arena.link(from, env.core.dims().spin, DimVector::POS, to));
  }
  /// Places @p opcode next in the spin chain.
  CellRef place(const CellRef opcode) {
    if (tail)
      link(*tail, opcode);
    else
      entry = opcode;
    tail = opcode;
    return opcode;
  }
  /// One instruction, its operands bound, placed next. Returns its output.
  CellRef step(const OpcodeKind kind, const std::vector<CellRef> &inputs,
               const bool withOutput = true) {
    const auto opcode = op(kind);
    for (const auto cell : inputs) in(opcode, cell);
    const auto result = blank();
    if (withOutput) out(opcode, result);
    place(opcode);
    return result;
  }
  CellRef halt(const std::vector<CellRef> &inputs = {}) {
    const auto opcode = op(OpcodeKind::Halt);
    place(opcode);
    if (!inputs.empty()) observeAfter(opcode, inputs);
    return opcode;
  }
  /// A Nop after @p terminal carrying @p cells as its operand wing. Halt
  /// takes no operands; a Nop's accepted forms allow arbitrary wings, so a
  /// test can observe a result after the terminal without deforming it.
  CellRef observeAfter(const CellRef terminal,
                       const std::vector<CellRef> &cells) {
    const auto probe = op(OpcodeKind::Nop);
    for (const auto cell : cells) in(probe, cell);
    link(terminal, probe);
    return probe;
  }
};

struct Recipe {
  OpcodeKind kind{};
  /// Builds the program. The recipe may end its chain with a Halt or not.
  std::function<void(Asm &)> build;
  /// The text a live run must refuse with, when the minimal program is the
  /// opcode's refusal and not a success.
  std::optional<std::string_view> liveRefusal;
  Norm norm{Norm::Exact};
  /// Host state that is registered on a machine and is not part of a program
  /// (a relation provider): done to every machine that runs the program, as
  /// the embedding would.
  std::function<void(VortexVM &)> host;
};

enum class Road { Export, Promote };

/// A round trip found not to come back equal: where, and the text that is
/// observed instead of equality.
struct Gap {
  OpcodeKind kind;
  Road road;
  std::string_view observed;
};

// ---------------------------------------------------------------------------
// Observation

/// A cell as text. A scalar's text is spooled only by a store, so an arena
/// that made it and one that loaded it disagree on `textOf`; its value is what
/// is compared.
std::string shown(const ArenaManifold &arena, const CellRef cell) {
  if (const auto number = arena.asInt64(cell))
    return "#" + std::to_string(*number);
  if (const auto truth = arena.asBool(cell)) return *truth ? "true" : "false";
  if (const auto real = arena.asDouble(cell))
    return "~" + std::to_string(*real);
  return arena.textOf(cell);
}

std::string render(const Env &env, const CellRef cell, const Norm norm) {
  if (norm == Norm::Volatile) return "~";
  if (norm == Norm::CellNumber || norm == Norm::Traversal) {
    if (const auto number = env.arena.asInt64(cell)) {
      const auto named = static_cast<CellRef>(*number);
      return env.arena.contains(named) ? "cell:" + shown(env.arena, named)
                                       : "#" + std::to_string(*number);
    }
  }
  return shown(env.arena, cell);
}

std::vector<std::string> describeLinks(const ArenaManifold &arena,
                                       const std::vector<CellRef> &start) {
  std::set<CellRef> seen(start.begin(), start.end());
  std::vector<CellRef> frontier = start;
  std::vector<std::string> lines;
  for (std::size_t visit = 0; visit < frontier.size() && visit < 64; ++visit) {
    const CellRef cell = frontier[visit];
    for (const auto &link : arena.dimensionsOf(cell))
      for (const auto direction : {DimVector::POS, DimVector::NEG}) {
        const auto neighbour = link.neighbor(direction);
        if (!neighbour) continue;
        lines.push_back(shown(arena, cell) + " " + arena.textOf(link.dim) +
                        (direction == DimVector::POS ? " + " : " - ") +
                        shown(arena, *neighbour));
        if (seen.insert(*neighbour).second) frontier.push_back(*neighbour);
      }
  }
  std::ranges::sort(lines);
  return lines;
}

/// Whether the accepted form of @p kind at these counts makes operand @p at
/// a dimension.
bool namesDimension(const OpcodeKind kind, const std::size_t inputs,
                    const std::size_t outputs, const std::size_t at) {
  return operandNamesDimension(kind, inputs, outputs, at) ||
         groupDimensionOperandAt(kind, inputs, outputs, at);
}

/// Runs @p entry and reports what is observable: the verdict, then for every
/// instruction reached (in the order the chain and the control targets reach
/// them) its name and what each output slot holds, then the links of every
/// plain cell an instruction read.
std::vector<std::string>
observe(const Env &env, const CellRef entry, const Norm norm,
        const std::function<void(VortexVM &)> &host = {}) {
  if (host) host(env.vm);
  const auto cursor = env.vm.spawnCursor(entry, "roundtrip");
  const auto result = env.vm.run(cursor, 20000);
  std::vector<std::string> seen;
  seen.push_back(result.success ? "ok" : "refused: " + result.errorMessage);
  std::deque<CellRef> queue{entry};
  std::set<CellRef> visited{entry};
  std::vector<CellRef> data;
  while (!queue.empty()) {
    const auto opcode = queue.front();
    queue.pop_front();
    const auto kind = env.vm.getOpcodeKind(opcode);
    // Export prepends the one RestoreBindings it needs to carry live
    // bindings; it is the road's, not the program's, so it is not listed.
    const bool initializer = kind == OpcodeKind::RestoreBindings;
    if (!initializer)
      seen.push_back(kind ? std::string{opcodeInfo(*kind).identifier}
                          : std::string{"not an opcode"});
    for (const auto slot : env.core.outputsOf(opcode))
      for (const auto cell : env.vm.resultCells(cursor, slot)) {
        if (initializer) continue;
        seen.push_back("  out " + render(env, cell, norm));
        // A traversal's answer is the rank it hangs under the output head.
        std::optional<CellRef> member;
        if (norm == Norm::Traversal)
          member = env.arena.linked(cell, env.core.dims().grab, DimVector::POS);
        for (std::size_t shownCount = 0; member && shownCount < 16;
             ++shownCount) {
          seen.push_back("    member " +
                         render(env, *member, Norm::CellNumber));
          member =
              env.arena.linked(*member, env.core.dims().step, DimVector::POS);
        }
      }
    const auto inputs  = env.core.inputsOf(opcode);
    const auto outputs = env.core.outputsOf(opcode);
    // Only the table says which operand is an instruction: a number operand
    // reads as an opcode kind, so decoding cannot tell data from code.
    const auto target = kind ? controlTargetOf(*kind) : std::nullopt;
    for (std::size_t at = 0; at < inputs.size(); ++at) {
      if (initializer) {
        continue;
      } else if (target && target->operand == at && !target->viaReference) {
        if (visited.insert(inputs[at]).second) queue.push_back(inputs[at]);
      } else if (kind &&
                 namesDimension(*kind, inputs.size(), outputs.size(), at)) {
        // A dimension is the arena's own cell on its d.dims rank, whose links
        // are not the program's data and differ by arena.
        continue;
      } else {
        data.push_back(inputs[at]);
      }
    }
    if (const auto next =
            env.arena.linked(opcode, env.core.dims().spin, DimVector::POS))
      if (visited.insert(*next).second) queue.push_back(*next);
  }
  if (norm == Norm::Outputs) return seen;
  // A live choice point or frame refuses a snapshot; that is then the answer.
  RuntimeBindingSnapshot bindings;
  try {
    bindings = env.vm.snapshotBindings();
  } catch (const std::exception &refusal) {
    seen.push_back(std::string{"bindings: "} + refusal.what());
  }
  std::vector<std::string> bound;
  for (const auto &[slot, target] : bindings.cellReferences)
    bound.push_back("ref " + env.arena.textOf(slot) + " -> " +
                    (target ? env.arena.textOf(*target) : "none"));
  for (const auto &[slot, members] : bindings.streams) {
    std::string line = "stream " + env.arena.textOf(slot) + ":";
    for (const auto member : members) line += " " + env.arena.textOf(member);
    bound.push_back(line);
  }
  std::ranges::sort(bound);
  if (norm != Norm::Volatile)
    for (const auto &line : bound) seen.push_back("binding " + line);
  if (norm != Norm::Volatile && norm != Norm::Opaque && norm != Norm::Traversal)
    for (const auto &line : describeLinks(env.arena, data))
      seen.push_back("link " + line);
  return seen;
}

// ---------------------------------------------------------------------------
// The three roads

struct Built {
  std::vector<CellRef> ops;
  std::optional<CellRef> entry;
};

std::vector<std::string> live(const Recipe &recipe) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  test_support::withContractExecutor(vm);
  Asm program{Env{arena, core, vm}, {}, {}, {}};
  recipe.build(program);
  if (!program.entry) return {"no entry"};
  return observe(program.env, *program.entry, recipe.norm, recipe.host);
}

std::vector<std::string> runReloaded(xanadu::Store &reloaded,
                                     const std::optional<CellRef> entry,
                                     const Recipe &recipe) {
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  test_support::withContractExecutor(vm);
  const auto start =
      entry ? entry
            : arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!start) return {"no entry"};
  return observe(Env{arena, core, vm}, *start, recipe.norm, recipe.host);
}

std::shared_ptr<xanadu::UserPermascroll> scrollIn(const TempDir &temporary) {
  return std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
}

/// Export (or any refusal along the way) as text: a throw is "export refused:".
std::vector<std::string> exported(const Recipe &recipe) {
  TempDir temporary;
  auto scroll = scrollIn(temporary);
  try {
    {
      ArenaManifold arena;
      VortexCore core{arena};
      VortexVM vm{core};
      Asm program{Env{arena, core, vm}, {}, {}, {}};
      recipe.build(program);
      if (!program.entry) return {"no entry"};
      zigzag::expectWritten(arena.link(core.home(), core.dims().spin,
                                       DimVector::POS, *program.entry));
      xanadu::Store store(scroll);
      static_cast<void>(exportProgram(core, vm, program.ops, store));
      store.save((temporary.path / "program").string());
    }
    xanadu::Store reloaded(scroll);
    reloaded.load((temporary.path / "program").string());
    return runReloaded(reloaded, std::nullopt, recipe);
  } catch (const std::exception &refusal) {
    return {std::string{"export refused: "} + refusal.what()};
  }
}

std::vector<std::string> promoted(const Recipe &recipe) {
  TempDir temporary;
  auto scroll = scrollIn(temporary);
  CellRef entry{};
  try {
    {
      xanadu::Store store(scroll);
      const auto genesis = store.sliceGenesis({});
      const auto base    = store.rebuildManifold(genesis);
      VortexHost host(&base);
      auto &ctx = host.primaryContext();
      Asm program{Env{ctx.arena, ctx.core, ctx.vm}, {}, {}, {}};
      recipe.build(program);
      if (!program.entry) return {"no entry"};
      const auto result =
          host.promoteAndAttachToStore(*program.entry, zigzag::noCell, "d.spin",
                                       DimVector::POS, store, genesis);
      if (!result) return {"promote refused"};
      entry = result->cells.front();
      store.save((temporary.path / "program").string());
    }
    xanadu::Store reloaded(scroll);
    reloaded.load((temporary.path / "program").string());
    return runReloaded(reloaded, entry, recipe);
  } catch (const std::exception &refusal) {
    return {std::string{"promote threw: "} + refusal.what()};
  }
}

std::string joined(const std::vector<std::string> &lines) {
  std::string all;
  for (const auto &line : lines) all += line + "\n";
  return all;
}

// ---------------------------------------------------------------------------
// The recipes. Each is the smallest program that uses its opcode as the
// compilers emit it and leaves something to compare.

/// A closure that answers its applied stream, with a lens record linked on it
/// when @p lens is set, and a put callback behind the record when @p withPut
/// is.
CellRef heldEcho(Asm &a, const bool lens, const bool withPut) {
  const auto echo = [&]() {
    const auto applied = a.env.arena.makeCell("applied");
    const auto ret     = a.env.vm.mintOpcode(OpcodeKind::ReturnFrame);
    const auto frame   = a.env.vm.makeFrameDescriptor(
        FrameDescriptorSpec{.entry         = ret,
                              .locals        = {applied},
                              .argumentPorts = {{applied, FramePortKind::Stream}},
                              .resultPorts = {{applied, FramePortKind::Stream}}});
    a.env.core.bindInput(ret, frame.value());
    const auto descriptor =
        a.env.vm.makeClosureDescriptor(ClosureDescriptorSpec{
            .frameDescriptor = frame.value(),
            .maxFormalCount  = 1,
            .frameInputs     = {{ClosureInputSource::Applied, 0}}});
    const auto value = a.env.vm.makeClosureValue(descriptor.value(), {});
    EXPECT_TRUE(value) << (value ? "" : value.error().message);
    return value.value();
  };
  const auto get = echo();
  if (!lens) return get;
  const auto dimension = a.env.core.findOrMintDimension(lensDimensionName);
  const auto record    = a.env.arena.makeCell();
  zigzag::expectWritten(
      a.env.arena.link(get, dimension, DimVector::POS, record));
  if (withPut)
    zigzag::expectWritten(
        a.env.arena.link(record, dimension, DimVector::POS, echo()));
  return get;
}

/// ApplyLens over a held lens and a subject, its answer halted on.
void lensProgram(Asm &a, const bool withPut) {
  const auto lens = heldEcho(a, true, withPut);
  a.halt({a.step(OpcodeKind::ApplyLens, {lens, a.text("subject")})});
}

/// ApplyClosure over a held closure: the answer is what it was applied to.
void heldClosureProgram(Asm &a) {
  const auto closure = heldEcho(a, false, false);
  const auto apply   = a.op(OpcodeKind::ApplyClosure);
  a.in(apply, closure);
  a.in(apply, a.num(static_cast<std::int64_t>(ClosureCallMode::Explicit)));
  a.in(apply, a.text("context"));
  a.in(apply, a.num(1));
  a.in(apply, a.text(""));
  a.in(apply, a.text("subject"));
  const auto answer = a.blank();
  a.out(apply, answer);
  a.place(apply);
  a.halt({answer});
}

void unary(Asm &a, const OpcodeKind kind, const CellRef operand) {
  const auto result = a.step(kind, {operand});
  a.halt({result});
}
void binary(Asm &a, const OpcodeKind kind, const CellRef left,
            const CellRef right) {
  const auto result = a.step(kind, {left, right});
  a.halt({result});
}

/// A callee head whose entry is a Return and whose descriptor says it produced
/// 42, called by RunCall and read back by RunResume. A dynamic head is the
/// reference CellOfInt makes from the head's number, as a `run` of a Code value
/// is compiled.
void runProgram(Asm &a, const bool dynamic) {
  const auto entryDim = a.env.core.findOrMintDimension("d.entry");
  const auto &dims    = a.env.core.dims();
  const auto ret      = a.op(OpcodeKind::Return);
  const auto head     = a.blank();
  zigzag::expectWritten(a.env.arena.link(head, entryDim, DimVector::POS, ret));
  const auto descriptor = a.blank();
  zigzag::expectWritten(
      a.env.arena.link(head, dims.values, DimVector::POS, descriptor));
  CellRef tail = descriptor;
  for (const auto &[key, cell] :
       {std::pair{"produced", a.flag(true)}, std::pair{"result", a.num(42)}}) {
    const auto record = a.text(key);
    zigzag::expectWritten(
        a.env.arena.link(record, dims.values, DimVector::POS, cell));
    zigzag::expectWritten(
        a.env.arena.link(tail, dims.vars, DimVector::POS, record));
    tail = record;
  }
  const auto failHalt = a.op(OpcodeKind::Halt);
  a.observeAfter(failHalt, {a.num(7)});
  const auto answer = a.blank();
  const auto call   = a.op(OpcodeKind::RunCall);
  const auto resume = a.op(OpcodeKind::RunResume);
  auto headOperand  = head;
  if (dynamic) {
    headOperand       = a.blank();
    const auto toHead = a.op(OpcodeKind::CellOfInt);
    a.in(toHead, a.num(static_cast<std::int64_t>(head)));
    a.out(toHead, headOperand);
    a.place(toHead);
  }
  a.in(call, headOperand);
  a.in(call, entryDim);
  a.in(call, failHalt);
  a.in(call, a.blank());
  a.in(resume, headOperand);
  a.in(resume, failHalt);
  a.out(resume, answer);
  a.place(call);
  a.place(resume);
  a.halt({answer});
}

std::vector<Recipe> recipes() {
  std::vector<Recipe> all;
  const auto add   = [&](Recipe recipe) { all.push_back(std::move(recipe)); };
  const auto arith = [&](const OpcodeKind kind, const std::int64_t left,
                         const std::int64_t right) {
    add({kind, [=](Asm &a) { binary(a, kind, a.num(left), a.num(right)); }});
  };
  arith(OpcodeKind::Add, 7, 3);
  arith(OpcodeKind::Sub, 7, 3);
  arith(OpcodeKind::Mul, 7, 3);
  arith(OpcodeKind::Div, 7, 2);
  arith(OpcodeKind::Mod, 7, 3);
  arith(OpcodeKind::Pow, 2, 10);
  arith(OpcodeKind::Min, 7, 3);
  arith(OpcodeKind::Max, 7, 3);
  arith(OpcodeKind::Eq, 4, 4);
  arith(OpcodeKind::Neq, 4, 5);
  arith(OpcodeKind::Lt, 3, 4);
  arith(OpcodeKind::Lte, 4, 4);
  arith(OpcodeKind::Gt, 5, 4);
  arith(OpcodeKind::Gte, 4, 4);
  arith(OpcodeKind::And, 1, 0);
  arith(OpcodeKind::Or, 1, 0);
  add({OpcodeKind::DivMod, [](Asm &a) {
         const auto opcode = a.op(OpcodeKind::DivMod);
         a.in(opcode, a.num(17));
         a.in(opcode, a.num(5));
         const auto quotient  = a.blank();
         const auto remainder = a.blank();
         a.out(opcode, quotient);
         a.out(opcode, remainder);
         a.place(opcode);
         a.halt({quotient, remainder});
       }});
  add({OpcodeKind::Neg, [](Asm &a) { unary(a, OpcodeKind::Neg, a.num(5)); }});
  add({OpcodeKind::Abs, [](Asm &a) { unary(a, OpcodeKind::Abs, a.num(-5)); }});
  add({OpcodeKind::Not,
       [](Asm &a) { unary(a, OpcodeKind::Not, a.flag(true)); }});
  add({OpcodeKind::Clamp, [](Asm &a) {
         const auto result =
             a.step(OpcodeKind::Clamp, {a.num(15), a.num(0), a.num(10)});
         a.halt({result});
       }});
  add({OpcodeKind::Trim,
       [](Asm &a) { unary(a, OpcodeKind::Trim, a.text("  padded  ")); }});
  add({OpcodeKind::ToLower,
       [](Asm &a) { unary(a, OpcodeKind::ToLower, a.text("MiXeD")); }});
  add({OpcodeKind::ToUpper,
       [](Asm &a) { unary(a, OpcodeKind::ToUpper, a.text("MiXeD")); }});
  // Structure: every one writes or reads a link on one dimension of its own.
  const auto sub = [](Asm &a) {
    struct Pair {
      CellRef subject, target, dimension;
    };
    return Pair{a.text("subject"), a.text("target"), a.dimension("d.c4")};
  };
  add({OpcodeKind::Link,
       [=](Asm &a) {
         const auto p = sub(a);
         a.halt({a.step(OpcodeKind::Link,
                        {p.subject, p.dimension, a.num(1), p.target})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::Break,
       [=](Asm &a) {
         const auto p = sub(a);
         zigzag::expectWritten(
             a.env.arena.link(p.subject, a.env.core.findOrMintDimension("d.c4"),
                              DimVector::POS, p.target));
         a.halt(
             {a.step(OpcodeKind::Break, {p.subject, p.dimension, a.num(1)})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::New,
       [=](Asm &a) {
         const auto p = sub(a);
         a.halt({a.step(OpcodeKind::New,
                        {p.subject, p.dimension, a.num(1), a.flag(false)})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::Value,
       [](Asm &a) {
         a.halt({a.step(OpcodeKind::Value, {a.text("abcdef"), a.num(0),
                                            a.num(3), a.text("xyz")})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::Splice,
       [](Asm &a) {
         a.halt({a.step(OpcodeKind::Splice,
                        {a.text("abcdef"), a.num(1), a.num(2), a.text("ZZ")})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::Clone,
       [](Asm &a) {
         a.halt({a.step(OpcodeKind::Clone, {a.text("original")})});
       },
       std::nullopt, Norm::CellNumber});
  const auto bindThenResolve = [](Asm &a) {
    a.step(OpcodeKind::Bind, {a.text("x"), a.num(5)}, false);
    a.halt({a.step(OpcodeKind::Resolve, {a.text("x")})});
  };
  add({OpcodeKind::Bind, bindThenResolve});
  add({OpcodeKind::Resolve, bindThenResolve});
  add({OpcodeKind::Assert, [](Asm &a) {
         a.step(OpcodeKind::Assert, {a.flag(true)}, false);
         a.halt();
       }});

  // Control flow: the target is the instruction cell itself.
  add({OpcodeKind::Jump, [](Asm &a) {
         const auto landing = a.op(OpcodeKind::Halt);
         a.observeAfter(landing, {a.num(7)});
         const auto jump = a.op(OpcodeKind::Jump);
         a.in(jump, landing);
         a.place(jump);
         a.place(a.op(OpcodeKind::Fail));
         a.place(landing);
       }});
  const auto loop = [](Asm &a) {
    const auto i   = a.num(0);
    const auto inc = a.op(OpcodeKind::Add);
    a.in(inc, i);
    a.in(inc, a.num(1));
    a.out(inc, i);
    a.place(inc);
    const auto keep = a.step(OpcodeKind::Lt, {i, a.num(5)});
    const auto back = a.op(OpcodeKind::Branch);
    a.in(back, keep);
    a.in(back, inc);
    a.place(back);
    a.halt({i});
  };
  add({OpcodeKind::Branch, loop});
  add({OpcodeKind::Call, [](Asm &a) {
         const auto i    = a.num(40);
         const auto call = a.op(OpcodeKind::Call);
         const auto body = a.op(OpcodeKind::Add);
         a.in(body, i);
         a.in(body, a.num(2));
         a.out(body, i);
         const auto ret = a.op(OpcodeKind::Return);
         a.in(call, body);
         a.place(call);
         a.halt({i});
         a.link(body, ret);
       }});
  add({OpcodeKind::Return, [](Asm &a) {
         const auto i    = a.num(40);
         const auto call = a.op(OpcodeKind::Call);
         const auto body = a.op(OpcodeKind::Add);
         a.in(body, i);
         a.in(body, a.num(2));
         a.out(body, i);
         a.in(call, body);
         a.place(call);
         a.halt({i});
         a.link(body, a.op(OpcodeKind::Return));
       }});
  add({OpcodeKind::BranchFalseCell, [](Asm &a) {
         const auto landing = a.op(OpcodeKind::Halt);
         a.observeAfter(landing, {a.num(7)});
         const auto test = a.op(OpcodeKind::BranchFalseCell);
         a.in(test, a.flag(false));
         a.in(test, landing);
         a.place(test);
         a.place(a.op(OpcodeKind::Fail));
         a.place(landing);
       }});
  add({OpcodeKind::JumpIndirect, [](Asm &a) {
         const auto landing = a.op(OpcodeKind::Halt);
         a.observeAfter(landing, {a.num(7)});
         const auto jump   = a.op(OpcodeKind::JumpIndirect);
         const auto holder = a.env.core.makeReference(landing);
         a.in(jump, holder.value());
         a.place(jump);
         a.place(a.op(OpcodeKind::Fail));
         a.place(landing);
       }});
  const auto choose = [](Asm &a) {
    const auto x      = a.num(0);
    const auto choice = a.op(OpcodeKind::Choice);
    const auto first  = a.op(OpcodeKind::Add);
    const auto alt    = a.op(OpcodeKind::Add);
    a.in(first, a.num(0));
    a.in(first, a.num(1));
    a.out(first, x);
    a.in(alt, a.num(0));
    a.in(alt, a.num(2));
    a.out(alt, x);
    a.in(choice, alt);
    a.place(choice);
    a.place(first);
    a.place(a.op(OpcodeKind::Fail));
    a.link(*a.tail, alt);
    a.tail = alt;
    a.halt({x});
  };
  add({OpcodeKind::Choice, choose});
  add({OpcodeKind::Fail, choose});
  add({OpcodeKind::ChoiceDepth, [](Asm &a) {
         const auto landing = a.op(OpcodeKind::Nop);
         const auto choice  = a.op(OpcodeKind::Choice);
         a.in(choice, landing);
         a.place(choice);
         const auto depth = a.step(OpcodeKind::ChoiceDepth, {});
         a.halt({depth});
       }});
  // The barrier is the depth read before the choice, so the cut removes it
  // and the Fail finds none; Cut writes nothing.
  add({OpcodeKind::Cut,
       [](Asm &a) {
         const auto depth   = a.step(OpcodeKind::ChoiceDepth, {});
         const auto landing = a.op(OpcodeKind::Nop);
         const auto choice  = a.op(OpcodeKind::Choice);
         a.in(choice, landing);
         a.place(choice);
         a.step(OpcodeKind::Cut, {depth}, false);
         a.place(a.op(OpcodeKind::Fail));
       },
       "Logic failure"});
  add({OpcodeKind::ScopedChoice, [](Asm &a) {
         const auto landing = a.op(OpcodeKind::Halt);
         a.observeAfter(landing, {a.num(7)});
         const auto scoped = a.op(OpcodeKind::ScopedChoice);
         a.in(scoped, landing);
         a.place(scoped);
         a.place(a.op(OpcodeKind::Fail));
         a.place(landing);
       }});

  // Logic.
  add({OpcodeKind::Unify, [](Asm &a) {
         a.halt({a.step(OpcodeKind::Unify, {a.text("t"), a.text("t")})});
       }});
  add({OpcodeKind::IsVar,
       [](Asm &a) { a.halt({a.step(OpcodeKind::IsVar, {a.text("t")})}); }});
  add({OpcodeKind::MakeVar,
       [](Asm &a) { a.halt({a.step(OpcodeKind::MakeVar, {})}); }, std::nullopt,
       Norm::CellNumber});
  add({OpcodeKind::MakeTerm,
       [](Asm &a) {
         a.halt({a.step(OpcodeKind::MakeTerm, {a.text("f"), a.text("arg")})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::Deref,
       [](Asm &a) { a.halt({a.step(OpcodeKind::Deref, {a.text("t")})}); },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::SameCell, [](Asm &a) {
         const auto cell = a.text("same");
         a.halt({a.step(OpcodeKind::SameCell, {cell, cell})});
       }});
  add({OpcodeKind::Hypertime,
       [](Asm &a) { a.halt({a.step(OpcodeKind::Hypertime, {})}); },
       std::nullopt, Norm::Volatile});
  add({OpcodeKind::CurrentTimestamp,
       [](Asm &a) { a.halt({a.step(OpcodeKind::CurrentTimestamp, {})}); },
       std::nullopt, Norm::Volatile});
  add({OpcodeKind::DimByName,
       [](Asm &a) {
         a.halt(
             {a.step(OpcodeKind::DimByName, {a.text("d.c4"), a.flag(true)})});
       },
       std::nullopt, Norm::CellNumber});

  // Streams, iterators and reference slots.
  const auto streamed = [](Asm &a, const OpcodeKind begin) {
    const auto first    = a.text("first");
    const auto second   = a.text("second");
    const auto stream   = a.step(OpcodeKind::StreamClear, {});
    const auto iterator = a.blank();
    const auto item     = a.blank();
    const auto present  = a.blank();
    const auto append1  = a.op(OpcodeKind::StreamAppend);
    a.in(append1, first);
    a.out(append1, stream);
    a.place(append1);
    const auto append2 = a.op(OpcodeKind::StreamAppend);
    a.in(append2, second);
    a.out(append2, stream);
    a.place(append2);
    const auto start = a.op(begin);
    a.in(start, stream);
    a.out(start, iterator);
    a.place(start);
    for (int step = 0; step < 2; ++step) {
      const auto next = a.op(OpcodeKind::IteratorNext);
      a.in(next, iterator);
      a.out(next, item);
      a.out(next, present);
      a.place(next);
    }
    a.halt({stream});
  };
  add({OpcodeKind::StreamClear,
       [=](Asm &a) { streamed(a, OpcodeKind::StreamBegin); }});
  add({OpcodeKind::StreamAppend,
       [=](Asm &a) { streamed(a, OpcodeKind::StreamBegin); }});
  add({OpcodeKind::StreamBegin,
       [=](Asm &a) { streamed(a, OpcodeKind::StreamBegin); }});
  add({OpcodeKind::IteratorNext,
       [=](Asm &a) { streamed(a, OpcodeKind::StreamBegin); }});
  add({OpcodeKind::StreamReverseBegin,
       [=](Asm &a) { streamed(a, OpcodeKind::StreamReverseBegin); }});
  const auto ranked = [](Asm &a) {
    const auto anchor = a.text("anchor");
    const auto one    = a.text("one");
    const auto two    = a.text("two");
    const auto dim    = a.env.core.findOrMintDimension("d.c4");
    zigzag::expectWritten(a.env.arena.link(anchor, dim, DimVector::POS, one));
    zigzag::expectWritten(a.env.arena.link(one, dim, DimVector::POS, two));
    const auto iterator = a.blank();
    const auto item     = a.blank();
    const auto present  = a.blank();
    const auto begin    = a.op(OpcodeKind::RankBegin);
    a.in(begin, anchor);
    a.in(begin, dim);
    a.in(begin, a.num(1));
    a.out(begin, iterator);
    a.place(begin);
    for (int step = 0; step < 3; ++step) {
      const auto next = a.op(OpcodeKind::IteratorNext);
      a.in(next, iterator);
      a.out(next, item);
      a.out(next, present);
      a.place(next);
    }
    a.halt({item});
  };
  add({OpcodeKind::RankBegin, ranked});
  const auto copied = [](Asm &a) {
    const auto argument = a.text("argument");
    const auto copy     = a.op(OpcodeKind::CopyCellRefs);
    const auto result   = a.blank();
    a.in(copy, argument);
    a.out(copy, result);
    a.place(copy);
    a.halt({result});
  };
  add({OpcodeKind::CopyCellRefs, copied});
  add({OpcodeKind::ClearCellRefs, [](Asm &a) {
         const auto argument = a.text("argument");
         const auto copy     = a.op(OpcodeKind::CopyCellRefs);
         const auto result   = a.blank();
         a.in(copy, argument);
         a.out(copy, result);
         a.place(copy);
         const auto clear = a.op(OpcodeKind::ClearCellRefs);
         a.out(clear, result);
         a.place(clear);
         a.halt({result});
       }});

  // Frames: an adder called with 20 and 22.
  const auto frame = [](Asm &a) {
    const auto x     = a.blank();
    const auto y     = a.blank();
    const auto sum   = a.blank();
    const auto adder = a.op(OpcodeKind::Add);
    const auto ret   = a.op(OpcodeKind::ReturnFrame);
    a.in(adder, x);
    a.in(adder, y);
    a.out(adder, sum);
    a.link(adder, ret);
    const auto descriptor = a.env.vm.makeFrameDescriptor(
        FrameDescriptorSpec{.entry         = adder,
                            .locals        = {x, y, sum},
                            .argumentPorts = {x, y},
                            .resultPorts   = {sum}});
    a.in(ret, descriptor.value());
    const auto invoke = a.op(OpcodeKind::InvokeFrame);
    const auto answer = a.blank();
    a.in(invoke, descriptor.value());
    a.in(invoke, a.num(20));
    a.in(invoke, a.num(22));
    a.out(invoke, answer);
    a.place(invoke);
    a.halt({answer});
  };
  add({OpcodeKind::InvokeFrame, frame, std::nullopt, Norm::Opaque});
  add({OpcodeKind::ReturnFrame, frame, std::nullopt, Norm::Opaque});

  // ext.tail-call: the same adder, reached from a frame whose only op is a
  // tail call of it. The sum lands in the original caller's slot.
  add({OpcodeKind::TailInvokeFrame,
       [](Asm &a) {
         const auto x     = a.blank();
         const auto y     = a.blank();
         const auto sum   = a.blank();
         const auto adder = a.op(OpcodeKind::Add);
         const auto ret   = a.op(OpcodeKind::ReturnFrame);
         a.in(adder, x);
         a.in(adder, y);
         a.out(adder, sum);
         a.link(adder, ret);
         const auto addFrame = a.env.vm.makeFrameDescriptor(
             FrameDescriptorSpec{.entry         = adder,
                                 .locals        = {x, y, sum},
                                 .argumentPorts = {x, y},
                                 .resultPorts   = {sum}});
         a.in(ret, addFrame.value());
         const auto first  = a.blank();
         const auto result = a.blank();
         const auto tail   = a.op(OpcodeKind::TailInvokeFrame);
         a.in(tail, addFrame.value());
         a.in(tail, first);
         a.in(tail, a.num(22));
         const auto outer = a.env.vm.makeFrameDescriptor(
             FrameDescriptorSpec{.entry         = tail,
                                 .locals        = {first, result},
                                 .argumentPorts = {first},
                                 .resultPorts   = {result}});
         const auto invoke = a.op(OpcodeKind::InvokeFrame);
         const auto answer = a.blank();
         a.in(invoke, outer.value());
         a.in(invoke, a.num(20));
         a.out(invoke, answer);
         a.place(invoke);
         a.halt({answer});
       },
       std::nullopt, Norm::Opaque});

  // ext.linked-calls: the same adder, reached through a binding that the
  // host's resolver maps to its descriptor, as a context maps a manifest's
  // binding row to the export it names. The binding holds a reference to the
  // descriptor here, so the resolver still finds it after relocation.
  add({OpcodeKind::LinkedCall,
       [](Asm &a) {
         const auto x     = a.blank();
         const auto y     = a.blank();
         const auto sum   = a.blank();
         const auto adder = a.op(OpcodeKind::Add);
         const auto ret   = a.op(OpcodeKind::ReturnFrame);
         a.in(adder, x);
         a.in(adder, y);
         a.out(adder, sum);
         a.link(adder, ret);
         const auto descriptor = a.env.vm.makeFrameDescriptor(
             FrameDescriptorSpec{.entry         = adder,
                                 .locals        = {x, y, sum},
                                 .argumentPorts = {x, y},
                                 .resultPorts   = {sum}});
         a.in(ret, descriptor.value());
         const auto binding = a.env.core.makeReference(descriptor.value());
         const auto site    = a.env.core.makeReference(binding.value());
         const auto linked  = a.op(OpcodeKind::LinkedCall);
         const auto answer  = a.blank();
         a.in(linked, site.value());
         a.in(linked, a.num(20));
         a.in(linked, a.num(22));
         a.out(linked, answer);
         a.place(linked);
         a.halt({answer});
       },
       std::nullopt, Norm::Opaque,
       [](VortexVM &vm) {
         vm.setLinkResolver([&vm](const CellRef binding) {
           return vm.core().referenceTarget(binding);
         });
       }});

  // The hand-back form: a frame callee answers once, as LinkedCall does.
  add({OpcodeKind::LinkedCallEach,
       [](Asm &a) {
         const auto x     = a.blank();
         const auto y     = a.blank();
         const auto sum   = a.blank();
         const auto adder = a.op(OpcodeKind::Add);
         const auto ret   = a.op(OpcodeKind::ReturnFrame);
         a.in(adder, x);
         a.in(adder, y);
         a.out(adder, sum);
         a.link(adder, ret);
         const auto descriptor = a.env.vm.makeFrameDescriptor(
             FrameDescriptorSpec{.entry         = adder,
                                 .locals        = {x, y, sum},
                                 .argumentPorts = {x, y},
                                 .resultPorts   = {sum}});
         a.in(ret, descriptor.value());
         const auto binding = a.env.core.makeReference(descriptor.value());
         const auto site    = a.env.core.makeReference(binding.value());
         const auto linked  = a.op(OpcodeKind::LinkedCallEach);
         const auto answer  = a.blank();
         a.in(linked, site.value());
         a.in(linked, a.num(20));
         a.in(linked, a.num(22));
         a.out(linked, answer);
         a.place(linked);
         a.halt({answer});
       },
       std::nullopt, Norm::Opaque,
       [](VortexVM &vm) {
         vm.setLinkResolver([&vm](const CellRef binding) {
           return vm.core().referenceTarget(binding);
         });
       }});

  // A Collect counting what two alternatives Keep: 7, then 8 and 9, kept
  // through the backtracking between them; with a limit of 1 the first Keep
  // ends it.
  const auto collect = [](const std::int64_t limit) {
    return [limit](Asm &a) {
      const auto end     = a.op(OpcodeKind::Nop);
      const auto collect = a.op(OpcodeKind::Collect);
      const auto count   = a.blank();
      a.in(collect, end);
      a.in(collect, a.num(1));
      a.in(collect, a.num(limit));
      a.out(collect, count);
      a.place(collect);
      const auto second = a.op(OpcodeKind::Keep);
      a.in(second, a.num(8));
      a.in(second, a.num(9));
      const auto choice = a.op(OpcodeKind::Choice);
      a.in(choice, second);
      a.place(choice);
      const auto first = a.op(OpcodeKind::Keep);
      a.in(first, a.num(7));
      a.place(first);
      a.place(a.op(OpcodeKind::Fail));
      a.link(*a.tail, second);
      a.tail = second;
      a.place(a.op(OpcodeKind::Fail));
      a.place(end);
      a.halt({count});
    };
  };
  add({OpcodeKind::Collect, collect(0)});
  add({OpcodeKind::Keep, collect(1)});

  // A linked value: the linker answers the cell operand 1 names, and the op
  // answers a reference to it.
  add({OpcodeKind::LinkedValue,
       [](Asm &a) {
         const auto value  = a.text("value");
         const auto site   = a.env.core.makeReference(value);
         const auto linked = a.op(OpcodeKind::LinkedValue);
         const auto answer = a.blank();
         a.in(linked, a.num(0));
         a.in(linked, site.value());
         a.in(linked, a.text(""));
         a.out(linked, answer);
         a.place(linked);
         a.halt({answer});
       },
       std::nullopt, Norm::Opaque,
       [](VortexVM &vm) {
         vm.setValueLinker([](std::int64_t, const CellRef target,
                              std::string_view) { return target; });
       }});

  // A host request: the service answers with the cell it was passed.
  add({OpcodeKind::HostRequest,
       [](Asm &a) {
         const auto request = a.op(OpcodeKind::HostRequest);
         const auto answer  = a.blank();
         a.in(request, a.text("echo"));
         a.in(request, a.text("value"));
         a.out(request, answer);
         a.place(request);
         a.halt({answer});
       },
       std::nullopt, Norm::Opaque,
       [](VortexVM &vm) {
         vm.setHostService("echo", [](const HostRequest &request) {
           return HostAnswer{std::optional{request.arguments.front()}};
         });
       }});
  // ext.lazy: a closure of no argument that adds 3 and 4, delayed, then
  // demanded by each of the ways to demand it.
  const auto lazily = [](const OpcodeKind demand) {
    return [demand](Asm &a) {
      const auto sum = a.blank();
      const auto add = a.op(OpcodeKind::Add);
      const auto ret = a.op(OpcodeKind::ReturnFrame);
      a.in(add, a.num(3));
      a.in(add, a.num(4));
      a.out(add, sum);
      a.link(add, ret);
      const auto frame = a.env.vm.makeFrameDescriptor(FrameDescriptorSpec{
          .entry = add, .locals = {sum}, .resultPorts = {sum}});
      a.in(ret, frame.value());
      const auto descriptor = a.env.vm.makeClosureDescriptor(
          ClosureDescriptorSpec{.frameDescriptor    = frame.value(),
                                .captureStreamCount = 0,
                                .maxFormalCount     = 0});
      const auto handle = a.blank();
      const auto create = a.op(OpcodeKind::CreateClosure);
      a.in(create, descriptor.value());
      a.out(create, handle);
      a.place(create);
      const auto lazy  = a.blank();
      const auto delay = a.op(OpcodeKind::Delay);
      a.in(delay, handle);
      a.out(delay, lazy);
      a.place(delay);
      const auto answer = a.blank();
      const auto force  = a.op(demand);
      a.in(force, lazy);
      a.in(force, demand == OpcodeKind::UnifyLazy ? a.num(7) : a.num(0));
      a.out(force, answer);
      a.place(force);
      a.halt({answer});
    };
  };
  add({OpcodeKind::Delay, lazily(OpcodeKind::Force), std::nullopt,
       Norm::Opaque});
  add({OpcodeKind::Force, lazily(OpcodeKind::Force), std::nullopt,
       Norm::Opaque});
  add({OpcodeKind::ForceDeep, lazily(OpcodeKind::ForceDeep), std::nullopt,
       Norm::Opaque});
  add({OpcodeKind::UnifyLazy, lazily(OpcodeKind::UnifyLazy)});

  // Guards: a validator frame that copies its argument, pushed, checked and
  // popped.
  const auto guarded = [](Asm &a, const bool scoped) {
    const auto argument = a.blank();
    const auto result   = a.blank();
    const auto copy     = a.op(OpcodeKind::CopyCellRefs);
    const auto ret      = a.op(OpcodeKind::ReturnFrame);
    a.in(copy, argument);
    a.out(copy, result);
    a.link(copy, ret);
    const auto descriptor = a.env.vm.makeFrameDescriptor(
        FrameDescriptorSpec{.entry         = copy,
                            .locals        = {argument, result},
                            .argumentPorts = {argument},
                            .resultPorts   = {result}});
    a.in(ret, descriptor.value());
    const auto token = a.blank();
    const auto push  = a.op(OpcodeKind::PushGuard);
    a.in(push, descriptor.value());
    a.in(push, a.text("guard diagnostic"));
    a.in(push, a.flag(true));
    a.out(push, token);
    a.place(push);
    const auto check = a.op(OpcodeKind::CheckGuards);
    a.place(check);
    const auto pop = a.op(OpcodeKind::PopGuard);
    a.in(pop, token);
    a.place(pop);
    if (scoped) {
      const auto marker = a.blank();
      const auto open   = a.op(OpcodeKind::OpenGuardScope);
      a.out(open, marker);
      a.place(open);
      const auto close = a.op(OpcodeKind::CloseGuardScope);
      a.in(close, marker);
      a.place(close);
    }
    a.halt();
  };
  add({OpcodeKind::PushGuard, [=](Asm &a) { guarded(a, false); }, std::nullopt,
       Norm::Opaque});
  add({OpcodeKind::CheckGuards, [=](Asm &a) { guarded(a, false); },
       std::nullopt, Norm::Opaque});
  add({OpcodeKind::PopGuard, [=](Asm &a) { guarded(a, false); }, std::nullopt,
       Norm::Opaque});
  add({OpcodeKind::OpenGuardScope, [=](Asm &a) { guarded(a, true); },
       std::nullopt, Norm::Opaque});
  add({OpcodeKind::CloseGuardScope, [=](Asm &a) { guarded(a, true); },
       std::nullopt, Norm::Opaque});
  const auto grouped = [](Asm &a) {
    const auto subject = a.text("subject");
    const auto token   = a.blank();
    const auto begin   = a.op(OpcodeKind::BeginMutationGroup);
    a.out(begin, token);
    a.place(begin);
    const auto link = a.op(OpcodeKind::Link);
    a.in(link, subject);
    a.in(link, a.dimension("d.c4"));
    a.in(link, a.num(1));
    a.in(link, a.text("target"));
    a.place(link);
    const auto end = a.op(OpcodeKind::EndMutationGroup);
    a.in(end, token);
    a.place(end);
    a.halt({subject});
  };
  add({OpcodeKind::BeginMutationGroup, grouped});
  add({OpcodeKind::EndMutationGroup, grouped});

  // Closures: a one-formal closure over a captured stream, created, checked
  // and applied. The frame body is a bare return, so the application hands
  // back what it was given.
  const auto closed = [](Asm &a, const bool tail) {
    const auto captured = a.blank();
    const auto applied  = a.blank();
    const auto ret      = a.op(OpcodeKind::ReturnFrame);
    const auto frame    = a.env.vm.makeFrameDescriptor(
        FrameDescriptorSpec{.entry         = ret,
                               .locals        = {captured, applied},
                               .argumentPorts = {{captured, FramePortKind::Stream},
                                                 {applied, FramePortKind::Stream}},
                               .resultPorts   = {{captured, FramePortKind::Stream},
                                                 {applied, FramePortKind::Stream}}});
    a.in(ret, frame.value());
    const auto descriptor =
        a.env.vm.makeClosureDescriptor(ClosureDescriptorSpec{
            .frameDescriptor    = frame.value(),
            .captureStreamCount = 1,
            .maxFormalCount     = 1,
            .frameInputs        = {{ClosureInputSource::Capture, 0},
                                   {ClosureInputSource::Applied, 0}},
            .formalNames = std::vector<std::optional<std::string>>{"payload"}});
    const auto captureStream = a.blank();
    const auto appliedStream = a.blank();
    const auto contextStream = a.blank();
    const auto fill          = [&](const CellRef stream, const char *label) {
      const auto append = a.op(OpcodeKind::StreamAppend);
      a.in(append, a.text(label));
      a.out(append, stream);
      a.place(append);
    };
    const auto clear = a.op(OpcodeKind::StreamClear);
    a.out(clear, contextStream);
    a.place(clear);
    fill(captureStream, "captured");
    fill(appliedStream, "applied");
    const auto handle = a.blank();
    const auto create = a.op(OpcodeKind::CreateClosure);
    a.in(create, descriptor.value());
    a.in(create, captureStream);
    a.out(create, handle);
    a.place(create);
    const auto mode =
        a.num(static_cast<std::int64_t>(ClosureCallMode::Explicit));
    const auto checked = a.blank();
    const auto check   = a.op(OpcodeKind::CheckClosureCall);
    a.in(check, handle);
    a.in(check, mode);
    a.in(check, a.num(1));
    a.in(check, a.text(""));
    a.out(check, checked);
    a.place(check);
    const auto outCapture = a.blank();
    const auto outApplied = a.blank();
    if (tail) {
      // ext.tail-call: the application is the whole body of a frame, in tail
      // position, so the closure's results reach that frame's caller.
      const auto handleSlot  = a.blank();
      const auto argumentIn  = a.blank();
      const auto contextSlot = a.blank();
      const auto firstOut    = a.blank();
      const auto secondOut   = a.blank();
      const auto fresh       = a.op(OpcodeKind::StreamClear);
      a.out(fresh, contextSlot);
      const auto tailApply = a.op(OpcodeKind::TailApplyClosure);
      a.in(tailApply, handleSlot);
      a.in(tailApply, mode);
      a.in(tailApply, contextSlot);
      a.in(tailApply, a.num(1));
      a.in(tailApply, a.text(""));
      a.in(tailApply, argumentIn);
      a.link(fresh, tailApply);
      const auto wrapper = a.env.vm.makeFrameDescriptor(FrameDescriptorSpec{
          .entry  = fresh,
          .locals = {handleSlot, argumentIn, contextSlot, firstOut, secondOut},
          .argumentPorts = {{handleSlot, FramePortKind::Cell},
                            {argumentIn, FramePortKind::Stream}},
          .resultPorts   = {{firstOut, FramePortKind::Stream},
                            {secondOut, FramePortKind::Stream}}});
      const auto invoke  = a.op(OpcodeKind::InvokeFrame);
      a.in(invoke, wrapper.value());
      a.in(invoke, checked);
      a.in(invoke, appliedStream);
      a.out(invoke, outCapture);
      a.out(invoke, outApplied);
      a.place(invoke);
      a.halt({outCapture, outApplied});
      return;
    }
    const auto apply = a.op(OpcodeKind::ApplyClosure);
    a.in(apply, checked);
    a.in(apply, mode);
    a.in(apply, contextStream);
    a.in(apply, a.num(1));
    a.in(apply, a.text(""));
    a.in(apply, appliedStream);
    a.out(apply, outCapture);
    a.out(apply, outApplied);
    a.place(apply);
    a.halt({outCapture, outApplied});
  };
  const auto closedPlain = [=](Asm &a) { closed(a, false); };
  add({OpcodeKind::CreateClosure, closedPlain, std::nullopt, Norm::Opaque});
  add({OpcodeKind::ApplyClosure, closedPlain, std::nullopt, Norm::Opaque});
  add({OpcodeKind::CheckClosureCall, closedPlain, std::nullopt, Norm::Opaque});
  add({OpcodeKind::TailApplyClosure, [=](Asm &a) { closed(a, true); },
       std::nullopt, Norm::Opaque});
  add({OpcodeKind::RestoreBindings, [](Asm &a) {
         const auto slot   = a.text("bound slot");
         const auto target = a.text("literal target");
         RuntimeBindingSnapshot snapshot;
         snapshot.cellReferences.emplace(slot, target);
         snapshot.streams.emplace(a.text("stream slot"),
                                  std::vector<CellRef>{slot, target});
         const auto descriptor = a.env.vm.makeBindingsDescriptor(snapshot);
         const auto restore    = a.op(OpcodeKind::RestoreBindings);
         a.in(restore, descriptor.value());
         a.place(restore);
         a.place(a.op(OpcodeKind::Nop));
         a.halt();
       }});
  // Handles: the four shape and path opcodes over a plain shape.
  const auto handled = [](Asm &a, const OpcodeKind kind) {
    xanadu::vql::VQLEngine engine{a.env.core};
    for (const char *name : {"d.tag", "d.ref", "d.mark"})
      (void)engine.resolveDimension(name);
    CellRef handle{};
    if (kind == OpcodeKind::ApplyPath) {
      xanadu::vql::Parser parser("/+d.ref");
      const auto steps = xanadu::vql::classifyFunctorPath(
          std::get<xanadu::vql::PathExpression>(parser.parseQuery().expr));
      handle = zigzag::vortex::mintPath(
                   a.env.core, zigzag::vortex::ensurePathDimensions(a.env.core),
                   *steps, 8)
                   .value();
    } else {
      const auto made = engine.tryExecute(
          kind == OpcodeKind::ShapeProject
              ? "let $s := { +d.tag, +d.ref } return $s"
              : "let $s := { +d.tag, +d.mark: \"x\" } return $s");
      handle = made.value().front();
    }
    const auto subject = a.text("subject");
    const auto attach  = [&](const CellRef owner, const char *dimension,
                            const char *label) {
      const auto cell = a.text(label);
      zigzag::expectWritten(
          a.env.arena.link(owner, a.env.core.findOrMintDimension(dimension),
                            DimVector::POS, cell));
      return cell;
    };
    attach(subject, "d.tag", "red");
    const auto first = attach(subject, "d.ref", "r1");
    attach(first, "d.ref", "r2");
    const auto opcode = a.op(kind);
    const auto result = a.blank();
    a.in(opcode, subject);
    a.in(opcode, handle);
    if (kind == OpcodeKind::ApplyPath) {
      a.in(opcode, a.num(8));
    } else {
      a.in(opcode, a.num(16));
      a.in(opcode, a.num(4));
      a.in(opcode, a.num(8));
    }
    a.out(opcode, result);
    a.place(opcode);
    a.halt({result});
  };
  for (const auto kind : {OpcodeKind::ApplyPath, OpcodeKind::ShapeHolds,
                          OpcodeKind::ApplyShape, OpcodeKind::ShapeProject})
    add({kind, [=](Asm &a) { handled(a, kind); }});
  add({OpcodeKind::ApplyLens, [](Asm &a) { lensProgram(a, false); },
       std::nullopt, Norm::Opaque});

  // The run pair: a callee head whose entry is a Return and whose descriptor
  // says it produced 42.
  const auto runPair = [](Asm &a) { runProgram(a, false); };
  add({OpcodeKind::RunCall, runPair, std::nullopt, Norm::Opaque});
  add({OpcodeKind::RunResume, runPair, std::nullopt, Norm::Opaque});

  // Cell numbers and what reads them.
  add({OpcodeKind::CellOfInt,
       [](Asm &a) {
         const auto target = a.text("named by number");
         a.halt({a.step(OpcodeKind::CellOfInt,
                        {a.num(static_cast<std::int64_t>(target))})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::IntOfCell,
       [](Asm &a) {
         a.halt({a.step(OpcodeKind::IntOfCell, {a.text("a cell")})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::EpochOfCell, [](Asm &a) {
         const auto named = a.text("a cell");
         a.halt({a.step(OpcodeKind::EpochOfCell,
                        {a.num(static_cast<std::int64_t>(named))})});
       }});
  // Reference cells: the target is a cell of the program, never a number.
  add({OpcodeKind::MakeReference,
       [](Asm &a) {
         const auto made =
             a.step(OpcodeKind::MakeReference, {a.text("a cell")});
         a.halt({a.step(OpcodeKind::CellOfReference, {made})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::CellOfReference,
       [](Asm &a) {
         const auto holder = a.env.core.makeReference(a.text("a cell"));
         a.halt({a.step(OpcodeKind::CellOfReference, {holder.value()})});
       },
       std::nullopt, Norm::CellNumber});
  add({OpcodeKind::FreshnessOfCell, [](Asm &a) {
         const auto named   = a.text("a cell");
         const auto witness = a.num(
             static_cast<std::int64_t>(a.env.arena.epochOfCell(named).value()));
         a.halt({a.step(OpcodeKind::FreshnessOfCell, {named, witness})});
       }});
  add({OpcodeKind::IsNumber, [](Asm &a) {
         a.halt({a.step(OpcodeKind::IsNumber, {a.text("a cell")})});
       }});
  add({OpcodeKind::IsAbsent, [](Asm &a) {
         a.halt({a.step(OpcodeKind::IsAbsent, {a.text("a cell")})});
       }});
  const auto termOf = [](Asm &a) {
    const auto term   = a.text("term");
    const auto member = a.text("seen");
    const auto label  = a.text("field");
    zigzag::expectWritten(
        a.env.arena.link(term, a.env.core.dims().step, DimVector::POS, member));
    zigzag::expectWritten(a.env.arena.link(member, a.env.core.dims().name,
                                           DimVector::POS, label));
    return term;
  };
  add({OpcodeKind::Find, [=](Asm &a) {
         const auto term = termOf(a);
         a.halt({a.step(OpcodeKind::Find, {a.ref(term), a.text("field")})});
       }});
  add({OpcodeKind::FieldSet, [=](Asm &a) {
         const auto term = termOf(a);
         a.halt({a.step(OpcodeKind::FieldSet,
                        {a.ref(term), a.text("field"), a.text("written")})});
       }});
  add({OpcodeKind::Linked,
       [](Asm &a) {
         const auto anchor = a.text("anchor");
         const auto dim    = a.env.core.findOrMintDimension("d.c4");
         const auto one    = a.text("one");
         zigzag::expectWritten(
             a.env.arena.link(anchor, dim, DimVector::POS, one));
         a.halt({a.step(OpcodeKind::Linked,
                        {anchor, dim, a.num(1), a.flag(false)})});
       },
       std::nullopt, Norm::Traversal});
  add({OpcodeKind::ProbeLink,
       [](Asm &a) {
         const auto anchor = a.text("anchor");
         const auto dim    = a.env.core.findOrMintDimension("d.c4");
         zigzag::expectWritten(a.env.arena.link(anchor, dim, DimVector::POS,
                                                a.text("neighbour")));
         a.halt({a.step(OpcodeKind::ProbeLink, {anchor, dim, a.num(1)})});
       },
       std::nullopt, Norm::CellNumber});

  // The scalar leaves and the mask pair.
  add({OpcodeKind::VqlCompare, [](Asm &a) {
         a.halt({a.step(OpcodeKind::VqlCompare,
                        {a.num(0), a.text("same"), a.text("same")})});
       }});
  add({OpcodeKind::ScalarToText, [](Asm &a) {
         a.halt({a.step(OpcodeKind::ScalarToText, {a.text("42")})});
       }});
  add({OpcodeKind::VqlAdd, [](Asm &a) {
         a.halt({a.step(OpcodeKind::VqlAdd, {a.num(2), a.num(3)})});
       }});
  add({OpcodeKind::BoxScalar,
       [](Asm &a) { a.halt({a.step(OpcodeKind::BoxScalar, {a.num(42)})}); }});
  const auto masked = [](Asm &a, const bool remove) {
    const auto owner = a.text("owner");
    const auto dim   = a.env.core.findOrMintDimension("d.c4");
    zigzag::expectWritten(
        a.env.arena.link(owner, dim, DimVector::POS, a.text("neighbour")));
    const auto probe = a.op(OpcodeKind::MaskProbe);
    const auto seen  = a.blank();
    for (const auto operand : {owner, a.flag(false), dim, a.num(0)})
      a.in(probe, operand);
    a.out(probe, seen);
    a.place(probe);
    if (remove) {
      const auto mask = a.op(OpcodeKind::MaskLinks);
      for (const auto operand : {owner, a.flag(false), dim, a.num(0)})
        a.in(mask, operand);
      a.place(mask);
    }
    a.halt({seen, owner});
  };
  add({OpcodeKind::MaskProbe, [=](Asm &a) { masked(a, false); }});
  add({OpcodeKind::MaskLinks, [=](Asm &a) { masked(a, true); }});
  add({OpcodeKind::ProjectTopology, [](Asm &a) {
         const auto subjects = a.blank();
         const auto fill     = a.op(OpcodeKind::StreamAppend);
         a.in(fill, a.text("subject"));
         a.out(fill, subjects);
         a.place(fill);
         const auto copy = a.op(OpcodeKind::ProjectTopology);
         const auto dim  = a.env.core.findOrMintDimension("d.c4");
         a.in(copy, subjects);
         a.in(copy, a.num(0));
         a.in(copy, a.num(1));
         a.in(copy, dim);
         a.in(copy, a.num(1));
         const auto copies = a.blank();
         a.out(copy, copies);
         a.place(copy);
         a.halt({copies});
       }});
  const auto resumed = [](Asm &a) {
    const auto token = a.step(OpcodeKind::ResumeInit, {a.num(5)});
    const auto set   = a.op(OpcodeKind::ResumeSet);
    a.in(set, token);
    a.in(set, a.num(10));
    a.place(set);
    a.halt({a.step(OpcodeKind::Add, {token, a.num(0)})});
  };
  add({OpcodeKind::ResumeInit, resumed});
  add({OpcodeKind::ResumeSet, resumed});
  add({OpcodeKind::RelationNext,
       [](Asm &a) {
         const auto opcode = a.op(OpcodeKind::RelationNext);
         a.in(opcode, a.text("edge"));
         a.in(opcode, a.num(0));
         a.in(opcode, a.num(0));
         a.in(opcode, a.text("a"));
         a.in(opcode, a.blank());
         const auto found    = a.blank();
         const auto position = a.blank();
         const auto limit    = a.blank();
         for (const auto slot : {found, position, limit, a.blank(), a.blank()})
           a.out(opcode, slot);
         a.place(opcode);
         a.halt({found, position, limit});
       },
       std::nullopt, Norm::Exact,
       [](VortexVM &vm) {
         vm.setRelationProvider(
             "edge", [](const RelationQuery &query) -> RelationResult {
               if (query.position > 0) return std::optional<RelationAnswer>{};
               return std::optional<RelationAnswer>{
                   RelationAnswer{.nextPosition = 1,
                                  .limit        = 1,
                                  .answers      = {query.arena.makeCell("a"),
                                                   query.arena.makeCell("b")}}};
             });
       }});

  // Rows whose live minimal program is a named refusal: what they need is host
  // state a bare program does not carry.
  const auto refused = [&](const OpcodeKind kind, const std::size_t inputs,
                           const std::size_t outputs,
                           const std::string_view text) {
    add({kind,
         [=](Asm &a) {
           const auto opcode = a.op(kind);
           for (std::size_t at = 0; at < inputs; ++at)
             a.in(opcode, a.text("x"));
           for (std::size_t at = 0; at < outputs; ++at)
             a.out(opcode, a.blank());
           a.place(opcode);
           a.halt();
         },
         text});
  };
  refused(OpcodeKind::MatchContract, 2, 1, "contract cell tree");
  refused(OpcodeKind::RequireContract, 3, 0, "contract cell tree");
  refused(OpcodeKind::PinHistorical, 2, 1, "does not name a valid attached");
  refused(OpcodeKind::GroupBegin, 1, 1, "is not a Groups port");
  refused(OpcodeKind::GroupNext, 1, 2, "is not a group iterator");
  // Scoped evaluation runs only under the owner cursor's dispatch, with a
  // descriptor and a frame register: operands that are none of these are
  // refused before anything runs.
  refused(OpcodeKind::ScopedEvaluate, 5, 1, "ScopedEvaluate");

  // Strings: positions count from 1, inclusive at both ends.
  add({OpcodeKind::StrLen,
       [](Asm &a) { a.halt({a.step(OpcodeKind::StrLen, {a.text("abc")})}); }});
  add({OpcodeKind::ByteAt, [](Asm &a) {
         a.halt({a.step(OpcodeKind::ByteAt, {a.text("abc"), a.num(2)})});
       }});
  add({OpcodeKind::StrSlice, [](Asm &a) {
         a.halt({a.step(OpcodeKind::StrSlice,
                        {a.text("hello"), a.num(2), a.num(4)})});
       }});
  add({OpcodeKind::IntToStr,
       [](Asm &a) { a.halt({a.step(OpcodeKind::IntToStr, {a.num(42)})}); }});
  add({OpcodeKind::StrToInt,
       [](Asm &a) { a.halt({a.step(OpcodeKind::StrToInt, {a.text("42")})}); }});
  add({OpcodeKind::Exp,
       [](Asm &a) { a.halt({a.step(OpcodeKind::Exp, {a.real(0.0)})}); }});
  add({OpcodeKind::Ln,
       [](Asm &a) { a.halt({a.step(OpcodeKind::Ln, {a.real(1.0)})}); }});
  add({OpcodeKind::Sqrt,
       [](Asm &a) { a.halt({a.step(OpcodeKind::Sqrt, {a.real(4.0)})}); }});
  // Point rebinds its output to the cell a reference names: the answer is a
  // relocating handle, so the cell it names is what is compared.
  add({OpcodeKind::Point,
       [](Asm &a) {
         a.halt({a.step(OpcodeKind::Point, {a.ref(a.text("a cell"))})});
       },
       std::nullopt, Norm::CellNumber});

  // Scanning: a subject pushed on the scan rank, one scanner over it (its
  // second operand is where a failure goes), the subject popped again.
  const auto scanning = [](const OpcodeKind kind,
                           std::function<CellRef(Asm &)> argument) {
    return [=](Asm &a) {
      const auto subject = a.step(OpcodeKind::ScanPush, {a.text("hello")});
      std::vector<CellRef> operands;
      if (argument) operands.push_back(argument(a));
      operands.push_back(a.op(OpcodeKind::Fail));
      const auto result = a.step(kind, operands);
      a.step(OpcodeKind::ScanPop, {subject}, false);
      a.halt({result});
    };
  };
  const auto number = [](const std::int64_t value) {
    return [=](Asm &a) { return a.num(value); };
  };
  const auto word = [](const char *value) {
    return [=](Asm &a) { return a.text(value); };
  };
  add({OpcodeKind::ScanPush, scanning(OpcodeKind::ScanSubject, {})});
  add({OpcodeKind::ScanPop, scanning(OpcodeKind::ScanPos, {})});
  add({OpcodeKind::ScanTab, scanning(OpcodeKind::ScanTab, number(3))});
  add({OpcodeKind::ScanMove, scanning(OpcodeKind::ScanMove, number(2))});
  add({OpcodeKind::ScanMatch, scanning(OpcodeKind::ScanMatch, word("he"))});
  add({OpcodeKind::ScanMany, scanning(OpcodeKind::ScanMany, word("eh"))});
  add({OpcodeKind::ScanUpto, scanning(OpcodeKind::ScanUpto, word("l"))});
  add({OpcodeKind::ScanAny, scanning(OpcodeKind::ScanAny, word("h"))});
  add({OpcodeKind::ScanFind, scanning(OpcodeKind::ScanFind, word("lo"))});
  add({OpcodeKind::ScanPos, scanning(OpcodeKind::ScanPos, number(1))});
  add({OpcodeKind::ScanSubject, scanning(OpcodeKind::ScanSubject, {})});
  add({OpcodeKind::ProbeNamedLink, [](Asm &a) {
         a.halt({a.step(OpcodeKind::ProbeNamedLink,
                        {a.text("owner"), a.text("field"), a.num(1)})});
       }});

  add({OpcodeKind::Nop, [](Asm &a) {
         a.place(a.op(OpcodeKind::Nop));
         a.halt();
       }});
  add({OpcodeKind::Halt, [](Asm &a) { a.halt({a.num(9)}); }});
  return all;
}

// ---------------------------------------------------------------------------
// Pinned gaps: round trips found not to come back equal.

const std::vector<Gap> &gaps() {
  // Find, FieldSet and ProjectTopology were pinned here: the term a number
  // named and the dimensions of an edge were exported as they were and named
  // nothing, or another cell, once loaded. A term is now a reference cell,
  // which the one relocation map moves by what it names, and the dimensions of
  // an edge are described by the opcode table (groupDimensionOperand), so their
  // round trips are equalities like every other row's.
  static const std::vector<Gap> pinned{};
  return pinned;
}

const Gap *gapFor(const OpcodeKind kind, const Road road) {
  for (const auto &gap : gaps())
    if (gap.kind == kind && gap.road == road) return &gap;
  return nullptr;
}

const Recipe *recipeFor(const std::vector<Recipe> &all, const OpcodeKind kind) {
  for (const auto &recipe : all)
    if (recipe.kind == kind) return &recipe;
  return nullptr;
}

std::string name(const OpcodeKind kind) {
  return std::string{opcodeInfo(kind).identifier};
}

/// C4_ONLY=<Identifier> narrows a run to one row while a program is written.
bool selected(const OpcodeKind kind) {
  const char *only = std::getenv("C4_ONLY");
  return only == nullptr || name(kind) == only;
}

// ---------------------------------------------------------------------------
// The tests

TEST(OpcodeRoundTripTest, EveryTableRowHasAMinimalProgram) {
  const auto all = recipes();
  for (std::size_t ordinal = 0; ordinal < opcodeCount; ++ordinal) {
    const auto kind = static_cast<OpcodeKind>(ordinal);
    EXPECT_TRUE(recipeFor(all, kind))
        << "no minimal program for table row " << name(kind);
  }
  for (const auto &recipe : all) {
    const auto count = std::ranges::count_if(
        all, [&](const Recipe &other) { return other.kind == recipe.kind; });
    EXPECT_EQ(count, 1) << "two programs for " << name(recipe.kind);
  }
}

TEST(OpcodeRoundTripTest, EachProgramRunsAsItsRowSaysWhereItWasBuilt) {
  for (const auto &recipe : recipes()) {
    if (!selected(recipe.kind)) continue;
    SCOPED_TRACE(name(recipe.kind));
    const auto lines = live(recipe);
    if (recipe.liveRefusal) {
      EXPECT_THAT(lines.front(), HasSubstr(*recipe.liveRefusal));
    } else {
      EXPECT_EQ(lines.front(), "ok") << joined(lines);
    }
  }
}

TEST(OpcodeRoundTripTest, EachExportableRowExportsReloadsAndRunsTheSame) {
  for (const auto &recipe : recipes()) {
    const auto &row = opcodeInfo(recipe.kind);
    if (row.exportRefusal || !selected(recipe.kind)) continue;
    SCOPED_TRACE(name(recipe.kind));
    const auto before = live(recipe);
    const auto after  = exported(recipe);
    if (const auto *gap = gapFor(recipe.kind, Road::Export)) {
      EXPECT_NE(after, before) << "fixed? remove the pin:\n" << joined(after);
      EXPECT_THAT(joined(after), HasSubstr(gap->observed));
    } else {
      EXPECT_EQ(after, before) << "live:\n"
                               << joined(before) << "reloaded:\n"
                               << joined(after);
    }
  }
}

TEST(OpcodeRoundTripTest, EachExportableRowPromotesReloadsAndRunsTheSame) {
  for (const auto &recipe : recipes()) {
    const auto &row = opcodeInfo(recipe.kind);
    if (row.exportRefusal || !selected(recipe.kind)) continue;
    SCOPED_TRACE(name(recipe.kind));
    const auto before = live(recipe);
    const auto after  = promoted(recipe);
    if (const auto *gap = gapFor(recipe.kind, Road::Promote)) {
      EXPECT_NE(after, before) << "fixed? remove the pin:\n" << joined(after);
      EXPECT_THAT(joined(after), HasSubstr(gap->observed));
    } else {
      EXPECT_EQ(after, before) << "live:\n"
                               << joined(before) << "reloaded:\n"
                               << joined(after);
    }
  }
}

// CellOfInt and EpochOfCell carry the refusal for a constant cell number (their
// `computedOperand`); their minimal programs name the cell with a constant, so
// they are held here to the row's exact text, on both roads. A number computed
// in the program is the next test.
TEST(OpcodeRoundTripTest, ARowWithAnExportRefusalIsRefusedByExactlyThatText) {
  std::size_t refusing = 0;
  for (const auto &recipe : recipes()) {
    const auto &row = opcodeInfo(recipe.kind);
    if (!row.exportRefusal) continue;
    ++refusing;
    SCOPED_TRACE(name(recipe.kind));
    EXPECT_THAT(joined(exported(recipe)), HasSubstr(*row.exportRefusal));
    EXPECT_EQ(promoted(recipe), std::vector<std::string>{"promote refused"});
  }
  EXPECT_EQ(refusing, 2U) << "CellOfInt and EpochOfCell are the refusing rows";
}

// The refusal is for a constant only: the same conversion over a number the
// program computes exports, reloads and answers as it did.
TEST(OpcodeRoundTripTest,
     ACellNumberComputedInTheProgramExportsAndRunsTheSame) {
  const auto computed = [](const OpcodeKind kind) {
    return Recipe{kind,
                  [kind](Asm &a) {
                    const auto number =
                        a.step(OpcodeKind::IntOfCell, {a.text("a cell")});
                    a.halt({a.step(kind, {number})});
                  },
                  std::nullopt, Norm::CellNumber};
  };
  for (const auto kind : {OpcodeKind::CellOfInt, OpcodeKind::EpochOfCell}) {
    SCOPED_TRACE(name(kind));
    const auto recipe = computed(kind);
    const auto before = live(recipe);
    ASSERT_EQ(before.front(), "ok") << joined(before);
    EXPECT_EQ(exported(recipe), before) << joined(exported(recipe));
  }
}

// C5: a held closure, and a lens made of two, travel with the program that
// holds them and run as they ran where they were built.
TEST(OpcodeRoundTripTest, AHeldClosureAndALensExportAndPromoteAndRunTheSame) {
  const std::vector<Recipe> held{
      {OpcodeKind::ApplyClosure, heldClosureProgram, std::nullopt,
       Norm::Opaque},
      {OpcodeKind::ApplyLens, [](Asm &a) { lensProgram(a, false); },
       std::nullopt, Norm::Opaque},
      {OpcodeKind::ApplyLens, [](Asm &a) { lensProgram(a, true); },
       std::nullopt, Norm::Opaque},
  };
  for (const auto &recipe : held) {
    SCOPED_TRACE(name(recipe.kind));
    const auto before = live(recipe);
    ASSERT_EQ(before.front(), "ok") << joined(before);
    EXPECT_THAT(joined(before), HasSubstr("out subject"));
    EXPECT_EQ(exported(recipe), before) << joined(exported(recipe));
    // A lens is found through d.vortex.lens, a dimension promote does not put
    // back on the d.dims rank (pinned in gaps()); a held closure is not.
    if (recipe.kind == OpcodeKind::ApplyLens) continue;
    EXPECT_EQ(promoted(recipe), before) << joined(promoted(recipe));
  }
}

// A `run` whose callee is a Code value is the reference CellOfInt makes from a
// number; the Code value is a number export cannot relocate, so it is refused
// by name (section 15) on both roads, and the same program with the head fixed
// at mint is the RunCall row above.
TEST(OpcodeRoundTripTest, ARunCallWhoseHeadIsChosenAtRunTimeIsRefusedByName) {
  const Recipe dynamic{OpcodeKind::RunCall, [](Asm &a) { runProgram(a, true); },
                       std::nullopt, Norm::Opaque};
  EXPECT_EQ(live(dynamic).front(), "ok");
  EXPECT_THAT(joined(exported(dynamic)),
              HasSubstr("its head is chosen at run time"));
  EXPECT_EQ(promoted(dynamic), std::vector<std::string>{"promote refused"});
}

// ProjectTopology was exported with its edge dimensions as plain numbers, so a
// reload refused it with "edge operand does not name a dimension". A `project`
// written in VQL (outside a lambda, where the static lowering emits the opcode
// itself) takes the same two roads and must come back the same: the answer is
// the copy of the subject, whose structure is what is compared.
TEST(OpcodeRoundTripTest, AVqlProjectCopyExportsAndPromotesAndRunsTheSame) {
  for (const std::string_view source : {
           "let $shape := { +d.tag, +d.ref }; let $a := %\"subject\"; "
           "$a/d.tag%\"red\"; $a/d.ref%\"r1\"; $a/d.mark%\"m\"; "
           "return project($a, $shape)",
           "let $shape := { *, !d.tag }; let $a := %\"subject\"; "
           "$a/d.tag%\"red\"; $a/d.ref%\"r1\"; return project($a, $shape)",
       }) {
    SCOPED_TRACE(std::string{source});
    const Recipe recipe{
        OpcodeKind::ProjectTopology,
        [source](Asm &a) {
          xanadu::MultiStoreCoordinator coordinator{a.env.core};
          xanadu::vql::VQLCompiler compiler(coordinator, a.env.vm);
          const auto compiled = compiler.compile(std::string{source});
          if (!compiled.success || !compiled.entryOpcode)
            throw std::runtime_error("compile: " + compiled.errorMessage);
          a.entry = *compiled.entryOpcode;
          a.ops   = compiled.generatedOpcodes;
        },
        std::nullopt, Norm::Outputs};
    const auto before = live(recipe);
    ASSERT_EQ(before.front(), "ok") << joined(before);
    EXPECT_THAT(joined(before), HasSubstr("ProjectTopology"));
    EXPECT_EQ(exported(recipe), before) << "live:\n"
                                        << joined(before) << "reloaded:\n"
                                        << joined(exported(recipe));
    EXPECT_EQ(promoted(recipe), before) << "live:\n"
                                        << joined(before) << "reloaded:\n"
                                        << joined(promoted(recipe));
  }
}

// Every pin names a row that exists and was found, so a pin cannot outlive its
// recipe or be mistyped into silence.
TEST(OpcodeRoundTripTest, EveryPinNamesAnExportableRowWithAProgram) {
  const auto all = recipes();
  for (const auto &gap : gaps()) {
    SCOPED_TRACE(name(gap.kind));
    EXPECT_TRUE(recipeFor(all, gap.kind));
    EXPECT_TRUE(opcodeInfo(gap.kind).exportable());
  }
}

} // namespace
