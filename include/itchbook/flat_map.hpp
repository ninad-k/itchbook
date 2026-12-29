// Open-addressing hash map from order id to pool index.
//
// Order lookup is on the hot path of every execute, cancel and delete, so this
// replaces std::unordered_map with a flat table: linear probing over one
// contiguous array, Fibonacci hashing, and backward-shift deletion so the
// table never accumulates tombstones however long the session runs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace itchbook {

class OrderIndexMap {
 public:
  static constexpr std::uint32_t kNotFound = 0xFFFF'FFFFu;

  explicit OrderIndexMap(std::size_t initial_capacity = 1024) {
    std::size_t capacity = 16;
    while (capacity < initial_capacity) {
      capacity <<= 1;
    }
    slots_.assign(capacity, Slot{});
    mask_ = capacity - 1;
    shift_ = shift_for(capacity);
  }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size(); }

  /// Returns the stored value, or kNotFound.
  [[nodiscard]] std::uint32_t find(std::uint64_t key) const noexcept {
    for (std::size_t i = ideal(key);; i = (i + 1) & mask_) {
      const Slot& slot = slots_[i];
      if (slot.value == kNotFound) {
        return kNotFound;
      }
      if (slot.key == key) {
        return slot.value;
      }
    }
  }

  /// Inserts a new key. Returns false and leaves the map unchanged if the key
  /// is already present. The value must not be kNotFound.
  bool insert(std::uint64_t key, std::uint32_t value) {
    if ((size_ + 1) * 2 > slots_.size()) {
      grow();
    }
    for (std::size_t i = ideal(key);; i = (i + 1) & mask_) {
      Slot& slot = slots_[i];
      if (slot.value == kNotFound) {
        slot.key = key;
        slot.value = value;
        ++size_;
        return true;
      }
      if (slot.key == key) {
        return false;
      }
    }
  }

  /// Removes a key. Returns the value it held, or kNotFound if absent.
  std::uint32_t erase(std::uint64_t key) noexcept {
    std::size_t i = ideal(key);
    for (;; i = (i + 1) & mask_) {
      const Slot& slot = slots_[i];
      if (slot.value == kNotFound) {
        return kNotFound;
      }
      if (slot.key == key) {
        break;
      }
    }
    const std::uint32_t removed = slots_[i].value;

    // Backward-shift deletion (Knuth, TAOCP vol. 3, algorithm 6.4R): close the
    // gap by moving back any later entry whose probe sequence passes through it.
    std::size_t j = i;
    for (;;) {
      j = (j + 1) & mask_;
      if (slots_[j].value == kNotFound) {
        break;
      }
      const std::size_t home = ideal(slots_[j].key);
      const bool home_between = i <= j ? (i < home && home <= j) : (i < home || home <= j);
      if (home_between) {
        continue;
      }
      slots_[i] = slots_[j];
      i = j;
    }
    slots_[i].value = kNotFound;
    --size_;
    return removed;
  }

  void clear() noexcept {
    for (Slot& slot : slots_) {
      slot.value = kNotFound;
    }
    size_ = 0;
  }

 private:
  struct Slot {
    std::uint64_t key = 0;
    std::uint32_t value = kNotFound;
  };

  static unsigned shift_for(std::size_t capacity) noexcept {
    unsigned bits = 0;
    while ((std::size_t{1} << bits) < capacity) {
      ++bits;
    }
    return 64u - bits;
  }

  [[nodiscard]] std::size_t ideal(std::uint64_t key) const noexcept {
    // Fibonacci hashing: multiply by 2^64 / phi and keep the top bits. Order
    // ids are close to sequential, and this spreads them evenly.
    return static_cast<std::size_t>((key * 0x9E37'79B9'7F4A'7C15ull) >> shift_);
  }

  void grow() {
    std::vector<Slot> old = std::move(slots_);
    const std::size_t capacity = old.size() * 2;
    slots_.assign(capacity, Slot{});
    mask_ = capacity - 1;
    shift_ = shift_for(capacity);
    size_ = 0;
    for (const Slot& slot : old) {
      if (slot.value != kNotFound) {
        insert(slot.key, slot.value);
      }
    }
  }

  std::vector<Slot> slots_;
  std::size_t mask_ = 0;
  std::size_t size_ = 0;
  unsigned shift_ = 0;
};

}  // namespace itchbook
