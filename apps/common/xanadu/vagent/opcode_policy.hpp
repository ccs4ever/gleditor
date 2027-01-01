/**
 * @file opcode_policy.hpp
 * @brief Which opcodes a VAgent fragment may contain, and which of them a
 *        pure fragment refuses (design/vortex-module-abi.md PR-2).
 *
 * This is VAgent policy, not an opcode fact, so it lives here rather than in
 * the shared opcode table. It names kinds only: every operand shape it answers
 * comes from the opcode's row in vortex/opcode_table.hpp, so VAgent keeps no
 * copy of arity, accepted forms or execution metadata.
 */
#ifndef COMMON_XANADU_VAGENT_OPCODE_POLICY_HPP
#define COMMON_XANADU_VAGENT_OPCODE_POLICY_HPP

#include <algorithm>
#include <array>
#include <cstddef>

#include "common/xanadu/vortex/opcode_table.hpp"

namespace xanadu::vagent {

using zigzag::vortex::OpcodeKind;

/// The kinds VAgent's validate accepts: one row each in its arity table.
/// The arity table is still built in opcode-table order (meta.cpp), so the
/// order of this list does not reach the bound tables.
inline constexpr std::array kValidatableKinds{
    OpcodeKind::Add,
    OpcodeKind::Sub,
    OpcodeKind::Mul,
    OpcodeKind::Div,
    OpcodeKind::DivMod,
    OpcodeKind::Mod,
    OpcodeKind::Neg,
    OpcodeKind::Eq,
    OpcodeKind::Neq,
    OpcodeKind::Lt,
    OpcodeKind::Lte,
    OpcodeKind::Gt,
    OpcodeKind::Gte,
    OpcodeKind::And,
    OpcodeKind::Or,
    OpcodeKind::Not,
    OpcodeKind::Link,
    OpcodeKind::Break,
    OpcodeKind::New,
    OpcodeKind::Value,
    OpcodeKind::Splice,
    OpcodeKind::Clone,
    OpcodeKind::Jump,
    OpcodeKind::Branch,
    OpcodeKind::Call,
    OpcodeKind::Return,
    OpcodeKind::Halt,
    OpcodeKind::Nop,
    OpcodeKind::Bind,
    OpcodeKind::Resolve,
    OpcodeKind::Assert,
    OpcodeKind::Abs,
    OpcodeKind::Min,
    OpcodeKind::Max,
    OpcodeKind::Clamp,
    OpcodeKind::Trim,
    OpcodeKind::ToLower,
    OpcodeKind::ToUpper,
    OpcodeKind::Unify,
    OpcodeKind::IsVar,
    OpcodeKind::MakeVar,
    OpcodeKind::MakeTerm,
    OpcodeKind::Deref,
    OpcodeKind::Choice,
    OpcodeKind::Fail,
    OpcodeKind::Cut,
    OpcodeKind::ChoiceDepth,
    OpcodeKind::Linked,
    OpcodeKind::SameCell, // whether a record has a field
    OpcodeKind::IsAbsent, // whether a place holds none
    OpcodeKind::Find,
    OpcodeKind::FieldSet,
    OpcodeKind::RunCall,
    OpcodeKind::RunResume,
    OpcodeKind::ProjectTopology,
    OpcodeKind::MaskProbe,
    OpcodeKind::CellOfInt,
    OpcodeKind::ApplyPath,
    OpcodeKind::ShapeHolds,
    OpcodeKind::ApplyShape,
    OpcodeKind::ShapeProject,
    OpcodeKind::StrLen,
    OpcodeKind::ByteAt,
    OpcodeKind::StrSlice,
    OpcodeKind::IntToStr,
    OpcodeKind::StrToInt,
    OpcodeKind::ScanPush,
    OpcodeKind::ScanPop,
    OpcodeKind::ScanTab,
    OpcodeKind::ScanMove,
    OpcodeKind::ScanMatch,
    OpcodeKind::ScanMany,
    OpcodeKind::ScanUpto,
    OpcodeKind::ScanAny,
    OpcodeKind::ScanFind,
    OpcodeKind::ScanPos,
    OpcodeKind::ScanSubject,
};

/// What only the compiler puts in a fragment: the code of lazy values, of
/// functions and of calls into other modules. Code that a program makes while
/// it runs may not have it.
inline constexpr std::array kCompiledKinds{
    OpcodeKind::CreateClosure,
    OpcodeKind::ApplyClosure,
    OpcodeKind::Delay,
    OpcodeKind::Force,
    OpcodeKind::ForceDeep,
    OpcodeKind::StreamClear,
    OpcodeKind::StreamAppend,
    OpcodeKind::StreamBegin,
    OpcodeKind::IteratorNext,
    OpcodeKind::Collect,
    OpcodeKind::Keep,
    OpcodeKind::MakeReference,
    OpcodeKind::CellOfReference,
    OpcodeKind::InvokeFrame,
    OpcodeKind::LinkedCallEach,
    OpcodeKind::HostRequest,
};
[[nodiscard]] constexpr bool vagentCompiles(const OpcodeKind kind) {
  return std::ranges::contains(kCompiledKinds, kind);
}

/// The structural writes a pure-flagged fragment refuses. Clone also carries
/// `sourceMutatingFrom` and VAgent has never counted it impure, so the set is
/// listed rather than derived from the core row.
inline constexpr std::array kImpureKinds{
    OpcodeKind::Link,       OpcodeKind::Break,  OpcodeKind::New,
    OpcodeKind::Value,      OpcodeKind::Splice, OpcodeKind::FieldSet,
    OpcodeKind::ApplyShape,
};

[[nodiscard]] constexpr bool vagentValidates(const OpcodeKind kind) {
  return std::ranges::find(kValidatableKinds, kind) != kValidatableKinds.end();
}

/// The scan ops that move the ambient scan cursor: ScanPush/ScanPop link and
/// unlink the scan rank, ScanTab/ScanMove write the cursor cell. They write
/// host state rather than the source graph, so they carry no
/// `sourceMutatingFrom`, but a pure-flagged fragment still refuses them.
inline constexpr std::array kCursorImpureKinds{
    OpcodeKind::ScanPush, OpcodeKind::ScanPop, OpcodeKind::ScanTab,
    OpcodeKind::ScanMove};

[[nodiscard]] constexpr bool vagentImpure(const OpcodeKind kind) {
  return std::ranges::find(kImpureKinds, kind) != kImpureKinds.end() ||
         std::ranges::find(kCursorImpureKinds, kind) !=
             kCursorImpureKinds.end();
}

// An impure kind the arity table did not hold could never be refused as
// impure; one without `sourceMutatingFrom` would mean the core structural-write
// test misses a write VAgent knows about (PR-2's "no exclusion is lost").
static_assert(std::ranges::all_of(kImpureKinds, [](const OpcodeKind kind) {
  return vagentValidates(kind) &&
         zigzag::vortex::opcodeInfo(kind).sourceMutatingFrom.has_value();
}));

/// The canonical shape VAgent validates: the row's `in`/`out`. It never falls
/// back to the VM's acceptedForms, because a form the VM keeps for another
/// front end is not automatically a form the VAgent compiler may emit.
[[nodiscard]] constexpr zigzag::vortex::OperandCount
vagentInputShape(const OpcodeKind kind) {
  return zigzag::vortex::opcodeInfo(kind).in;
}
[[nodiscard]] constexpr zigzag::vortex::OperandCount
vagentOutputShape(const OpcodeKind kind) {
  return zigzag::vortex::opcodeInfo(kind).out;
}
/// A `#`-labelled Nop is a host call (#OPT_COALESCE, #BOOL_NOT, …): the VM's
/// Nop arm hands its rendered inputs to the host-op handler and lands one
/// result. Beside the row's bare (0, 0) shape VAgent admits these wings, up
/// to the most inputs VortexStdLib::serviceHostOp reads.
inline constexpr std::size_t kHostCallMaxInputs = 4;
[[nodiscard]] constexpr bool vagentHostCallShape(const OpcodeKind kind,
                                                 const std::size_t inputs,
                                                 const std::size_t outputs) {
  return kind == OpcodeKind::Nop && outputs == 1 &&
         inputs <= kHostCallMaxInputs;
}
/// A Link with no cell to put there reads the neighbor instead, which writes
/// nothing: VAgent admits that shape beside the write's (4, 1), for a loop to
/// go along a list.
inline constexpr std::size_t kLinkReadInputs = 3;
[[nodiscard]] constexpr bool vagentReadsLink(const OpcodeKind kind,
                                             const std::size_t inputs) {
  return kind == OpcodeKind::Link && inputs == kLinkReadInputs;
}
[[nodiscard]] constexpr bool vagentAcceptsOperands(const OpcodeKind kind,
                                                   const std::size_t inputs,
                                                   const std::size_t outputs) {
  return vagentValidates(kind) && ((vagentInputShape(kind).accepts(inputs) &&
                                    vagentOutputShape(kind).accepts(outputs)) ||
                                   (vagentReadsLink(kind, inputs) &&
                                    vagentOutputShape(kind).accepts(outputs)) ||
                                   vagentHostCallShape(kind, inputs, outputs));
}

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_OPCODE_POLICY_HPP
