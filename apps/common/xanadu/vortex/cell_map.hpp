/**
 * @file cell_map.hpp
 * @brief A map keyed by cell whose copy costs nothing until one side writes.
 *
 * A choice point keeps the VM's cell-keyed tables as they were, and a
 * goal-directed program opens one for nearly every statement. Copying a hash
 * table of a few thousand entries each time was most of what such a program
 * did. A CellMap is a radix tree over the cell number with shared nodes: a copy
 * shares the root, and a write copies only the nodes between it and the entry.
 */
#ifndef COMMON_XANADU_VORTEX_CELL_MAP_HPP
#define COMMON_XANADU_VORTEX_CELL_MAP_HPP

#include <algorithm>
#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/zigzag/manifold.hpp"

namespace zigzag::vortex {

/// The part of std::unordered_map's interface the VM's tables use. An iterator
/// reads, in cell order, and a write to its map ends it.
template <class Value> class CellMap {
  static constexpr unsigned kBits   = 4;
  static constexpr std::size_t kFan = std::size_t{1} << kBits;

public:
  using key_type    = CellRef;
  using mapped_type = Value;
  using value_type  = std::pair<const CellRef, Value>;
  using size_type   = std::size_t;

private:
  /// A leaf holds the entries of kFan neighbouring cells. A node above it holds
  /// kFan children, of which only the ones with entries are present.
  struct Leaf {
    Leaf() = default;
    Leaf(const Leaf &other) {
      for (std::size_t i = 0; i < kFan; ++i)
        if (other.entries[i]) entries[i].emplace(*other.entries[i]);
    }
    Leaf &operator=(const Leaf &) = delete;
    std::array<std::optional<value_type>, kFan> entries;
  };
  struct Branch {
    std::array<std::shared_ptr<void>, kFan> children;
  };

  static constexpr std::size_t digit(const CellRef key, const unsigned level) {
    return (static_cast<std::uint64_t>(key) >> (kBits * level)) & (kFan - 1);
  }
  [[nodiscard]] bool covers(const CellRef key) const {
    const unsigned bits = kBits * (height_ + 1);
    return bits >= 64 || (static_cast<std::uint64_t>(key) >> bits) == 0;
  }
  /// @p node as this map's own, copied first when another map shares it.
  template <class Node> static Node &own(std::shared_ptr<void> &node) {
    if (!node)
      node = std::make_shared<Node>();
    else if (node.use_count() != 1)
      node = std::make_shared<Node>(*static_cast<const Node *>(node.get()));
    else
      std::atomic_thread_fence(std::memory_order_acquire);
    return *static_cast<Node *>(node.get());
  }
  [[nodiscard]] const value_type *seek(const CellRef key) const {
    if (!root_ || !covers(key)) return nullptr;
    const void *node = root_.get();
    for (unsigned level = height_; level > 0; --level) {
      node =
          static_cast<const Branch *>(node)->children[digit(key, level)].get();
      if (!node) return nullptr;
    }
    const auto &entry = static_cast<const Leaf *>(node)->entries[digit(key, 0)];
    return entry ? &*entry : nullptr;
  }
  std::optional<value_type> &slot(const CellRef key) {
    while (!covers(key)) {
      if (root_) {
        auto above         = std::make_shared<Branch>();
        above->children[0] = std::move(root_);
        root_              = std::move(above);
      }
      ++height_;
    }
    std::shared_ptr<void> *node = &root_;
    for (unsigned level = height_; level > 0; --level)
      node = &own<Branch>(*node).children[digit(key, level)];
    return own<Leaf>(*node).entries[digit(key, 0)];
  }
  /// The first entry under @p node whose key is at least @p from.
  static const value_type *first(const void *node, const unsigned level,
                                 const std::uint64_t base,
                                 const std::uint64_t from) {
    if (!node) return nullptr;
    const auto step = std::uint64_t{1} << (kBits * level);
    for (std::size_t i = from > base ? (from - base) / step : 0; i < kFan;
         ++i) {
      if (level == 0) {
        if (const auto &entry = static_cast<const Leaf *>(node)->entries[i])
          return &*entry;
      } else if (const auto *const found =
                     first(static_cast<const Branch *>(node)->children[i].get(),
                           level - 1, base + i * step, from)) {
        return found;
      }
    }
    return nullptr;
  }

public:
  class const_iterator {
  public:
    using iterator_category = std::forward_iterator_tag;
    using value_type        = CellMap::value_type;
    using difference_type   = std::ptrdiff_t;
    using pointer           = const value_type *;
    using reference         = const value_type &;
    const_iterator()        = default;
    reference operator*() const { return *entry_; }
    pointer operator->() const { return entry_; }
    const_iterator &operator++() {
      const auto next = static_cast<std::uint64_t>(entry_->first) + 1;
      entry_          = map_->from(next);
      return *this;
    }
    const_iterator operator++(int) {
      auto before = *this;
      ++*this;
      return before;
    }
    bool operator==(const const_iterator &other) const {
      return entry_ == other.entry_;
    }

  private:
    friend class CellMap;
    const_iterator(const CellMap *map, pointer entry)
        : map_(map), entry_(entry) {}
    const CellMap *map_{nullptr};
    pointer entry_{nullptr};
  };
  using iterator = const_iterator;

  CellMap()                           = default;
  CellMap(const CellMap &)            = default;
  CellMap &operator=(const CellMap &) = default;
  CellMap(CellMap &&other) noexcept { swap(other); }
  CellMap &operator=(CellMap &&other) noexcept {
    CellMap taken(std::move(other));
    swap(taken);
    return *this;
  }
  ~CellMap() = default;

  [[nodiscard]] const_iterator begin() const { return {this, from(0)}; }
  [[nodiscard]] const_iterator end() const { return {this, nullptr}; }
  [[nodiscard]] const_iterator find(const CellRef key) const {
    return {this, seek(key)};
  }
  [[nodiscard]] bool contains(const CellRef key) const {
    return seek(key) != nullptr;
  }
  [[nodiscard]] const Value &at(const CellRef key) const {
    if (const auto *const entry = seek(key)) return entry->second;
    throw std::out_of_range("CellMap::at");
  }
  [[nodiscard]] size_type size() const { return size_; }
  [[nodiscard]] bool empty() const { return size_ == 0; }
  /// The nodes hold sixteen entries each and are made as they are written.
  void reserve(size_type) {}

  Value &operator[](const CellRef key) {
    auto &entry = slot(key);
    if (!entry) {
      entry.emplace(key, Value{});
      ++size_;
    }
    return entry->second;
  }
  void insert_or_assign(const CellRef key, Value value) {
    (*this)[key] = std::move(value);
  }
  /// Adds the entry unless the key has one.
  std::pair<const_iterator, bool> emplace(const CellRef key, Value value) {
    const bool added = !contains(key);
    if (added) (*this)[key] = std::move(value);
    return {find(key), added};
  }
  /// For a map that is only a set of cells.
  void insert(const CellRef key)
    requires std::same_as<Value, std::monostate>
  {
    (*this)[key] = {};
  }
  size_type erase(const CellRef key) {
    if (!contains(key)) return 0;
    slot(key).reset();
    --size_;
    return 1;
  }
  template <class Predicate> size_type eraseIf(Predicate &&predicate) {
    std::vector<CellRef> gone;
    for (const auto &entry : *this)
      if (predicate(entry)) gone.push_back(entry.first);
    for (const CellRef key : gone) erase(key);
    return gone.size();
  }
  void clear() { *this = CellMap{}; }
  void swap(CellMap &other) noexcept {
    std::swap(root_, other.root_);
    std::swap(height_, other.height_);
    std::swap(size_, other.size_);
  }
  friend void swap(CellMap &a, CellMap &b) noexcept { a.swap(b); }
  bool operator==(const CellMap &other) const {
    return root_ == other.root_ ||
           (size_ == other.size_ && std::equal(begin(), end(), other.begin()));
  }

private:
  [[nodiscard]] const value_type *from(const std::uint64_t key) const {
    return first(root_.get(), height_, 0, key);
  }

  std::shared_ptr<void> root_;
  unsigned height_{0};
  size_type size_{0};
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_CELL_MAP_HPP
