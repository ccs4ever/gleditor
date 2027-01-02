#include "common/xanadu/vortex/cell_map.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <random>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

using zigzag::CellRef;
using zigzag::vortex::CellMap;

namespace {

using Model = std::map<CellRef, int>;

void expectSame(const CellMap<int> &map, const Model &model) {
  ASSERT_EQ(map.size(), model.size());
  auto entry = map.begin();
  for (const auto &[key, value] : model) {
    ASSERT_NE(entry, map.end());
    EXPECT_EQ(entry->first, key);
    EXPECT_EQ(entry->second, value);
    EXPECT_EQ(map.at(key), value);
    ++entry;
  }
  EXPECT_EQ(entry, map.end());
}

} // namespace

TEST(VortexCellMapTest, ACopyKeepsWhatItHeldWhileTheOtherSideWrites) {
  CellMap<int> live;
  live[5]         = 1;
  live[4096]      = 2;
  const auto kept = live;
  live[5]         = 9;
  live[70'000]    = 3;
  live.erase(4096);
  expectSame(kept, {{5, 1}, {4096, 2}});
  expectSame(live, {{5, 9}, {70'000, 3}});
  EXPECT_FALSE(kept == live);
  EXPECT_THROW(static_cast<void>(live.at(4096)), std::out_of_range);
}

// Opens and takes nested copies the way choice points do, against std::map.
TEST(VortexCellMapTest, AgreesWithAnOrderedMapUnderNestedCopies) {
  std::mt19937 random{7};
  const auto below = [&](const std::uint32_t n) { return random() % n; };
  CellMap<int> live;
  Model model;
  std::vector<std::pair<CellMap<int>, Model>> kept;
  for (int step = 0; step < 20'000; ++step) {
    const auto key = static_cast<CellRef>(below(4) ? below(600) : random());
    switch (below(8)) {
    case 0:
      if (kept.size() < 12) kept.emplace_back(live, model);
      break;
    case 1:
      if (!kept.empty()) {
        live  = std::move(kept.back().first);
        model = std::move(kept.back().second);
        kept.pop_back();
      }
      break;
    case 2:
      EXPECT_EQ(live.erase(key), model.erase(key));
      break;
    case 3:
      EXPECT_EQ(live.emplace(key, step).second,
                model.emplace(key, step).second);
      break;
    default:
      live[key]  = step;
      model[key] = step;
    }
    EXPECT_EQ(live.contains(key), model.contains(key));
    if (step % 1000 == 0) expectSame(live, model);
  }
  expectSame(live, model);
  for (const auto &[map, was] : kept) expectSame(map, was);
  const auto odd = [](const auto &entry) { return entry.second % 2 != 0; };
  EXPECT_EQ(live.eraseIf(odd), std::erase_if(model, odd));
  expectSame(live, model);
}

TEST(VortexCellMapTest, ASetOfCellsInsertsAndHoldsNothingElse) {
  CellMap<std::monostate> set;
  set.insert(3);
  set.insert(3);
  EXPECT_EQ(set.size(), 1u);
  EXPECT_TRUE(set.contains(3));
  EXPECT_FALSE(set.contains(4));
  set.clear();
  EXPECT_TRUE(set.empty());
}
