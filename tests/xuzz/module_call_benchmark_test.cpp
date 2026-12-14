/**
 * @file module_call_benchmark_test.cpp
 * @brief The per-call benchmark of the module ABI (vortex-module-abi.md
 *        §7.5, §7.10, PR-14, PR-20): what a call costs through a Context
 *        (a scope's choice point, the call's sentinel, the arming of its
 *        budget, the write scan and the call-end steps) against the same
 *        routine run by VortexStdLib::call and by the bare VM.
 *
 * Reports numbers only. §7.5's alternative, a VortexVM::savepoint() for
 * per-call scopes, is its own card (OAF-21) and is decided from these.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"

namespace zigzag::vortex {
namespace {

namespace abi = zigzag::vortex::abi;
using Clock   = std::chrono::steady_clock;

/// The median over @p batches of the mean time of one of @p perBatch calls,
/// in microseconds.
template <class Call>
double perCall(const int batches, const int perBatch, Call &&call) {
  std::vector<double> samples;
  for (int b = 0; b < batches; ++b) {
    const auto start = Clock::now();
    for (int i = 0; i < perBatch; ++i) call();
    samples.push_back(
        std::chrono::duration<double, std::micro>(Clock::now() - start)
            .count() /
        perBatch);
  }
  std::ranges::sort(samples);
  return samples[samples.size() / 2];
}

TEST(ModuleCallBenchmarkTest, PerCallCostAgainstTheStdlibAndTheBareVm) {
  constexpr int kBatches  = 21;
  constexpr int kPerBatch = 200;
  test_support::AbiFixture f;
  auto callee = f.callable("std:math", "add");
  ASSERT_TRUE(callee) << callee.error().message;
  const auto entry = f.entry("std:math", "add");
  ASSERT_TRUE(entry);
  const std::vector<abi::Value> args{abi::Value{std::int64_t{2}},
                                     abi::Value{std::int64_t{3}}};
  const auto request = abi::CallRequest{.callee       = *callee,
                                        .positional   = args,
                                        .named        = {},
                                        .budget       = {},
                                        .cancellation = {}};

  // A scope per call: the shape a host that commits each call writes.
  const double scoped = perCall(kBatches, kPerBatch, [&] {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto done = f.context->invoke(*scope, request);
    ASSERT_TRUE(std::holds_alternative<abi::Returned>(done.outcome));
    ASSERT_TRUE(scope->end(abi::ScopeEnd::Commit));
  });
  // Many calls in one scope: the call's own sentinel, arming and scan.
  auto shared = f.context->beginScope({});
  ASSERT_TRUE(shared);
  const double inScope = perCall(kBatches, kPerBatch, [&] {
    const auto done = f.context->invoke(*shared, request);
    ASSERT_TRUE(std::holds_alternative<abi::Returned>(done.outcome));
  });
  ASSERT_TRUE(shared->end(abi::ScopeEnd::Rollback));

  const std::vector<CellValue> raw{std::int64_t{2}, std::int64_t{3}};
  const double stdlib = perCall(kBatches, kPerBatch, [&] {
    ASSERT_FALSE(f.stdlib.call(*entry, raw).empty());
  });

  // The bare VM: the actuals already in the wings, one cursor reused.
  const auto inputs = f.stdlib.routineInputs(*entry);
  ASSERT_EQ(inputs.size(), 2U);
  f.core.writeValue(inputs[0], 0, std::nullopt, CellValue{std::int64_t{2}});
  f.core.writeValue(inputs[1], 0, std::nullopt, CellValue{std::int64_t{3}});
  const CellRef cursor = f.vm.spawnCursor(*entry, "bench");
  const double bare    = perCall(kBatches, kPerBatch, [&] {
    f.vm.setCursorOpcode(cursor, *entry);
    ASSERT_TRUE(f.vm.run(cursor, 1000).success);
  });

  std::printf("[per-call] scope_per_call_us=%.2f call_in_scope_us=%.2f "
              "stdlib_call_us=%.2f bare_vm_us=%.2f "
              "scope_per_call/stdlib=%.1fx call_in_scope/bare=%.1fx\n",
              scoped, inScope, stdlib, bare, scoped / stdlib, inScope / bare);
  EXPECT_GT(scoped, 0.0);
}

// A choice point copies the cell-keyed VM tables (PR-20), so the per-call
// price grows with what the VM holds; the same call with many live memo
// pins shows that growth.
TEST(ModuleCallBenchmarkTest, PerCallCostWithLiveVmTables) {
  test_support::AbiFixture f;
  auto callee = f.callable("std:math", "add");
  ASSERT_TRUE(callee) << callee.error().message;
  const std::vector<abi::Value> args{abi::Value{std::int64_t{2}},
                                     abi::Value{std::int64_t{3}}};
  const auto request = abi::CallRequest{.callee       = *callee,
                                        .positional   = args,
                                        .named        = {},
                                        .budget       = {},
                                        .cancellation = {}};
  const auto measure = [&] {
    return perCall(11, 200, [&] {
      auto scope = f.context->beginScope({});
      ASSERT_TRUE(scope);
      const auto done = f.context->invoke(*scope, request);
      ASSERT_TRUE(std::holds_alternative<abi::Returned>(done.outcome));
      ASSERT_TRUE(scope->end(abi::ScopeEnd::Commit));
    });
  };
  const double empty = measure();
  // Memo pins are cell-keyed VM state a choice point carries.
  constexpr std::size_t kPins = 2000;
  const auto add              = f.entry("std:math", "add");
  ASSERT_TRUE(add);
  for (std::size_t i = 0; i < kPins; ++i) {
    const auto pin = f.stdlib.memoize(*add, "bench-" + std::to_string(i));
    ASSERT_TRUE(pin) << pin.error();
  }
  const double loaded = measure();
  // The bare run of the same op with the same pins, so what the pins cost
  // the op itself is told apart from what they cost the call's choice point.
  const auto inputs = f.stdlib.routineInputs(*add);
  f.core.writeValue(inputs[0], 0, std::nullopt, CellValue{std::int64_t{2}});
  f.core.writeValue(inputs[1], 0, std::nullopt, CellValue{std::int64_t{3}});
  const CellRef cursor = f.vm.spawnCursor(*add, "bench");
  const double bare    = perCall(11, 200, [&] {
    f.vm.setCursorOpcode(cursor, *add);
    ASSERT_TRUE(f.vm.run(cursor, 1000).success);
  });
  std::printf("[per-call] empty_tables_us=%.2f with_%zu_memo_pins_us=%.2f "
              "ratio=%.2fx bare_vm_with_pins_us=%.2f\n",
              empty, kPins, loaded, loaded / empty, bare);
  EXPECT_GT(loaded, 0.0);
}

} // namespace
} // namespace zigzag::vortex
