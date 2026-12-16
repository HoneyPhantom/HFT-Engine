#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

#include "hft/common/platform.hpp"

namespace hft::exchange {

inline constexpr std::uint32_t kNullIdx = 0xFFFFFFFFU;

template <typename T>
class OrderPool {
    static_assert(std::is_trivially_copyable_v<T>);

    union Slot {
        T value;
        std::uint32_t next_free;
        Slot() noexcept : next_free(kNullIdx) {}
    };

public:
    explicit OrderPool(std::size_t capacity) noexcept
        : slots_(capacity), capacity_(capacity) {
        reset();
    }

    void reset() noexcept {
        if (capacity_ == 0) {
            free_head_ = kNullIdx;
            return;
        }
        for (std::size_t i = 0; i + 1 < capacity_; ++i) {
            slots_[i].next_free = static_cast<std::uint32_t>(i + 1);
        }
        slots_[capacity_ - 1].next_free = kNullIdx;
        free_head_ = 0;
        active_count_ = 0;
    }

    [[nodiscard]] HFT_FORCEINLINE std::uint32_t allocate() noexcept {
        if (free_head_ == kNullIdx) [[unlikely]] {
            return kNullIdx;
        }
        const std::uint32_t idx = free_head_;
        free_head_ = slots_[idx].next_free;
        ++active_count_;
        return idx;
    }

    HFT_FORCEINLINE void deallocate(std::uint32_t idx) noexcept {
        HFT_INVARIANT(idx < capacity_);
        slots_[idx].next_free = free_head_;
        free_head_ = idx;
        --active_count_;
    }

    [[nodiscard]] HFT_FORCEINLINE T& operator[](std::uint32_t idx) noexcept {
        HFT_INVARIANT(idx < capacity_);
        return slots_[idx].value;
    }

    [[nodiscard]] HFT_FORCEINLINE const T& operator[](std::uint32_t idx) const noexcept {
        HFT_INVARIANT(idx < capacity_);
        return slots_[idx].value;
    }

    [[nodiscard]] std::size_t active_count() const noexcept { return active_count_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

private:
    std::vector<Slot> slots_;
    std::size_t capacity_{0};
    std::uint32_t free_head_{kNullIdx};
    std::size_t active_count_{0};
};

template <typename Key, typename Hasher>
class FlatIndexMap {
    struct Entry {
        Key key{};
        std::uint32_t value{kNullIdx};
        bool occupied{false};
    };

public:
    explicit FlatIndexMap(std::size_t capacity_pow2) noexcept
        : mask_(capacity_pow2 - 1), table_(capacity_pow2) {
        HFT_INVARIANT(capacity_pow2 >= 2 && (capacity_pow2 & (capacity_pow2 - 1)) == 0);
    }

    void clear() noexcept {
        for (auto& e : table_) {
            e.occupied = false;
        }
        size_ = 0;
    }

    [[nodiscard]] HFT_FORCEINLINE std::uint32_t find(const Key& key) const noexcept {
        std::size_t idx = hasher_(key) & mask_;
        while (table_[idx].occupied) {
            if (table_[idx].key == key) [[likely]] {
                return table_[idx].value;
            }
            idx = (idx + 1) & mask_;
        }
        return kNullIdx;
    }

    [[nodiscard]] HFT_FORCEINLINE bool insert(const Key& key, std::uint32_t value) noexcept {
        if (size_ * 4 >= table_.size() * 3) [[unlikely]] {
            return false;
        }
        std::size_t idx = hasher_(key) & mask_;
        while (table_[idx].occupied) {
            if (table_[idx].key == key) [[unlikely]] {
                return false;
            }
            idx = (idx + 1) & mask_;
        }
        table_[idx].key = key;
        table_[idx].value = value;
        table_[idx].occupied = true;
        ++size_;
        return true;
    }

    HFT_FORCEINLINE bool erase(const Key& key) noexcept {
        std::size_t hole = hasher_(key) & mask_;
        while (table_[hole].occupied) {
            if (table_[hole].key == key) [[likely]] {
                std::size_t curr = (hole + 1) & mask_;
                while (table_[curr].occupied) {
                    const std::size_t ideal = hasher_(table_[curr].key) & mask_;
                    if (((hole - ideal) & mask_) < ((curr - ideal) & mask_)) {
                        table_[hole] = table_[curr];
                        hole = curr;
                    }
                    curr = (curr + 1) & mask_;
                }
                table_[hole].occupied = false;
                --size_;
                return true;
            }
            hole = (hole + 1) & mask_;
        }
        return false;
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }

private:
    std::size_t mask_{0};
    std::size_t size_{0};
    std::vector<Entry> table_;
    Hasher hasher_{};
};

}  // namespace hft::exchange
