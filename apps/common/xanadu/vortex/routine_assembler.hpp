/**
 * @file routine_assembler.hpp
 * @brief Assembles one standard-library routine as Vortex code: a frame
 *        every language calls the same way, through InvokeFrame, an applied
 *        closure or a linked call.
 *
 * A routine written with it runs in an activation of its own, so it may be
 * re-entered (a `map` whose function maps) and may be called from inside a
 * running program, which a native host routine cannot. The assembler owns
 * the frame's bookkeeping: ports, locals, the instruction chain and the
 * labels of its branches; what a routine does is the opcodes it emits.
 */
#ifndef COMMON_XANADU_VORTEX_ROUTINE_ASSEMBLER_HPP
#define COMMON_XANADU_VORTEX_ROUTINE_ASSEMBLER_HPP

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include <gleditor/cpp26.hpp>

namespace zigzag::vortex {

class RoutineAssembler {
public:
  /// A branch target. placeLabel() puts it in the chain once.
  struct Label {
    CellRef op;
  };
  using Body = gleditor::cpp26::function_ref<void(CellRef item)>;

  /// Begins the routine @p name, which labels its instructions.
  RoutineAssembler(VortexCore &core, VortexVM &vm, std::string_view name);

  // -- ports ----------------------------------------------------------------
  /// The next argument, one cell the caller must supply.
  CellRef argument();
  /// The next argument, which a caller may leave out: a register that holds
  /// the argument, or @p fallback when none is given. Every argument after
  /// it is optional too.
  CellRef optionalArgument(CellRef fallback);
  /// The next argument, a list: a stream of its values, held as one.
  CellRef listArgument();
  /// All arguments from here on, as one stream. The last port.
  CellRef restArguments();
  /// A value the function was made with (closure()), one cell or none. Before
  /// every argument.
  CellRef capture();
  /// The routine's one answer, a cell; left unwritten, the answer is absent.
  CellRef result();
  /// The routine's one answer, a list: an empty stream to append to.
  CellRef listResult();
  /// The routine itself, for a call of it from its own body (InvokeFrame).
  [[nodiscard]] CellRef self() const noexcept { return descriptor_; }

  // -- registers and constants ----------------------------------------------
  CellRef local();
  /// Makes @p cell, which code the routine enters writes, a register of its
  /// own: each call has its own, and what is written there goes with it.
  void own(CellRef cell) { locals_.push_back(cell); }
  CellRef constant(std::int64_t value);
  CellRef constant(double value);
  CellRef constant(std::string_view text);
  /// A constant true or false. Named apart: a text literal would convert.
  CellRef truth(bool value);

  // -- instructions ---------------------------------------------------------
  /// Appends one instruction to the chain.
  CellRef op(OpcodeKind kind, std::initializer_list<CellRef> inputs,
             std::initializer_list<CellRef> outputs = {}) {
    return op(kind, std::span<const CellRef>{inputs},
              std::span<const CellRef>{outputs});
  }
  CellRef op(OpcodeKind kind, std::span<const CellRef> inputs,
             std::span<const CellRef> outputs);
  /// Appends one instruction whose label is a host-op dispatch name.
  CellRef namedOp(std::string_view name, OpcodeKind kind,
                  std::span<const CellRef> inputs,
                  std::span<const CellRef> outputs);
  [[nodiscard]] Label label();
  RoutineAssembler &placeLabel(Label label);
  RoutineAssembler &jump(Label target);
  RoutineAssembler &branchUnless(CellRef condition, Label target);
  /// Points @p to at the cell @p from names; absent when it names none.
  RoutineAssembler &copyRef(CellRef from, CellRef to);
  /// A register that is true when @p cell is structural nil: a `[]` term with
  /// a self-link on the dedicated nil dimension. A user string "[]" has no
  /// such link. The @p nilDim argument is retained for call-site compatibility;
  /// the runtime predicate resolves the dimension structurally.
  CellRef structuralNil(CellRef cell, DimRef nilDim);
  /// A register that is true when @p slot names a cell.
  CellRef present(CellRef slot);
  /// Stops the run with @p message unless @p condition is true.
  RoutineAssembler &require(CellRef condition, std::string_view message);

  // -- idioms ---------------------------------------------------------------
  /// Runs @p body for @p first and then every cell after it along
  /// @p dimension, once each; not at all when @p first names no cell. The
  /// rank is read as the walk goes.
  RoutineAssembler &forEachFrom(CellRef first, CellRef dimension,
                                CellRef direction, Body body);
  /// Adds the cell @p item names to the stream @p stream.
  RoutineAssembler &append(CellRef stream, CellRef item);
  /// A register that is false.
  CellRef falsity();
  /// A register that is true.
  CellRef truth();
  /// A register holding a list with nothing in it yet.
  CellRef emptyList();
  /// Runs @p body for every cell of the stream @p stream.
  RoutineAssembler &forEachIn(CellRef stream, Body body, bool reversed = false);
  /// A register naming a fresh cell with the value of the cell @p from names.
  CellRef copyOf(CellRef from);
  /// Applies the function @p fn to @p arguments; a register naming its
  /// answer, the first where the function answers a stream, as a function
  /// written in VQL does.
  /// @p single stops the run when the function answers more than one value.
  CellRef apply(CellRef fn, std::initializer_list<CellRef> arguments,
                bool single = false) {
    return apply(fn, std::span<const CellRef>{arguments}, single);
  }
  CellRef apply(CellRef fn, std::span<const CellRef> arguments,
                bool single = false);
  /// apply() in two halves, for a routine with several calls and one place
  /// that reads the answer: the call, whose answer stands in @p answer as the
  /// function gave it, and the reading.
  void applyInto(CellRef answer, CellRef fn,
                 std::span<const CellRef> arguments);
  CellRef firstAnswer(CellRef answer, bool single);
  /// A register naming a new function: the routine @p descriptor, whose
  /// capture()s are the cells @p captured name now.
  CellRef closure(CellRef descriptor, std::span<const CellRef> captured);
  /// Applies the function @p fn, of no arguments, for its first answer only:
  /// a register naming it, absent when the function answers nothing or fails.
  CellRef firstOf(CellRef fn);

  /// A rank under construction along @p dimension: append() adds a cell at
  /// its end, headInto() hands out its first cell (absent for none).
  class Rank {
  public:
    Rank(RoutineAssembler &as, CellRef dimension);
    Rank &append(CellRef cell);
    Rank &headInto(CellRef slot);

  private:
    RoutineAssembler &as_;
    CellRef dimension_;
    CellRef anchor_;
    CellRef tail_;
  };

  /// Ends the routine with a return and writes its descriptor: a frame
  /// descriptor, or a closure descriptor when an argument is optional. The
  /// cell a library module exports.
  CellRef finish();

  /// Every instruction minted so far: what a module that holds the routine
  /// lists among its own.
  [[nodiscard]] const std::vector<CellRef> &instructions() const noexcept {
    return instructions_;
  }

  [[nodiscard]] CellRef one() const noexcept { return one_; }
  [[nodiscard]] CellRef zero() const noexcept { return zero_; }
  [[nodiscard]] CellRef minusOne() const noexcept { return minusOne_; }

private:
  CellRef emit(OpcodeKind kind, std::span<const CellRef> inputs,
               std::span<const CellRef> outputs);
  CellRef emit(OpcodeKind kind, std::initializer_list<CellRef> inputs,
               std::initializer_list<CellRef> outputs) {
    return emit(kind, std::span<const CellRef>{inputs},
                std::span<const CellRef>{outputs});
  }
  void chain(CellRef instruction);

  VortexCore &core_;
  VortexVM &vm_;
  std::string name_;
  CellRef descriptor_;
  CellRef zero_;
  CellRef one_;
  CellRef minusOne_;
  std::optional<CellRef> entry_;
  std::optional<CellRef> tail_;
  std::optional<CellRef> emptyContext_;
  std::vector<CellRef> locals_;
  std::vector<CellRef> instructions_;
  std::vector<FramePort> arguments_;
  std::vector<FramePort> results_;
  std::size_t captures_{0};
  std::size_t required_{0};
  bool rest_{false};
};

} // namespace zigzag::vortex

#endif
