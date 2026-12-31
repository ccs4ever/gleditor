/**
 * @file lazy_code.hpp
 * @brief A lazy value whose body is one opcode, for a test that needs one no
 *        front end made.
 */
#pragma once

#include <initializer_list>
#include <stdexcept>

#include "common/xanadu/vortex/vortex_vm.hpp"

namespace test_support {

/// A lazy value, not evaluated yet, that comes to what @p kind gives for
/// @p inputs, or to nothing for Fail.
inline zigzag::CellRef
lazyOf(zigzag::vortex::VortexVM &vm, const zigzag::vortex::OpcodeKind kind,
       const std::initializer_list<zigzag::CellRef> inputs) {
  using namespace zigzag::vortex;
  auto &core      = vm.core();
  auto &arena     = core.arena();
  const auto then = [&](const zigzag::CellRef op, const zigzag::CellRef next) {
    zigzag::expectWritten(
        arena.link(op, core.dims().spin, zigzag::DimVector::POS, next));
  };
  const auto result = arena.makeCell();
  const auto body   = vm.mintOpcode(kind);
  for (const zigzag::CellRef input : inputs) core.bindInput(body, input);
  if (kind != OpcodeKind::Fail) core.bindOutput(body, result);
  const auto back = vm.mintOpcode(OpcodeKind::ReturnFrame);
  then(body, back);
  const auto frame = vm.makeFrameDescriptor(FrameDescriptorSpec{
      .entry = body, .locals = {result}, .resultPorts = {result}});
  if (!frame) throw std::runtime_error("the body's frame is refused");
  core.bindInput(back, *frame);
  const auto descriptor = vm.makeClosureDescriptor(ClosureDescriptorSpec{
      .frameDescriptor = *frame, .captureStreamCount = 0, .maxFormalCount = 0});
  if (!descriptor) throw std::runtime_error("the body's closure is refused");
  const auto closure = arena.makeCell();
  const auto make    = vm.mintOpcode(OpcodeKind::CreateClosure);
  core.bindInput(make, *descriptor);
  core.bindOutput(make, closure);
  then(make, vm.mintOpcode(OpcodeKind::Halt));
  const auto made = vm.run(vm.spawnCursor(make, "lazy-code"), 10);
  if (!made.success) throw std::runtime_error(made.errorMessage);
  return vm.makeLazy(vm.resultCell(closure).value());
}

} // namespace test_support
