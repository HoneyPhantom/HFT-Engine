#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

#include "hft/common/platform.hpp"

namespace hft::exchange {

inline constexpr std::uint32_t kNullIdx = 0xFFFFFFFFU;

template <typename T>
class OrderPool {
    static_assert(std::is_trivially_copyable_v<T>);

    union alignas(alignof(T)) Slot {
        T value;
        std::uint32_t next_free;
        Slot() noexcept : next_free(kNullIdx) {}
    };

    static_assert(alignof(Slot) == alignof(T));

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
    std::size_t active_count_{0};
    std::uint32_t free_head_{kNullIdx};
};

// 8-slot SWAR SwissTable with triangular group probing to eliminate primary clustering.
template <typename Key, typename Hasher>
class FlatIndexMap {
    static constexpr std::size_t kGroupWidth = 8;
    static constexpr std::uint8_t kEmpty = 0x00;
    static constexpr std::uint8_t kDeleted = 0x01;
    static constexpr std::uint64_t kLow7 = 0x7F7F7F7F7F7F7F7FULL;
    static constexpr std::uint64_t kMsbs = 0x8080808080808080ULL;
    static constexpr std::uint64_t kOnes = 0x0101010101010101ULL;

    struct alignas(16) Entry {
        Key key{};
        std::uint32_t value{kNullIdx};
    };

public:
    explicit FlatIndexMap(std::size_t capacity_pow2) noexcept
        : group_mask_((capacity_pow2 / kGroupWidth) - 1),
          capacity_(capacity_pow2),
          ctrl_(capacity_pow2 / kGroupWidth, 0ULL),
          entries_(capacity_pow2) {
        HFT_INVARIANT(capacity_pow2 >= kGroupWidth &&
                      (capacity_pow2 & (capacity_pow2 - 1)) == 0);
    }

    void clear() noexcept {
        std::fill(ctrl_.begin(), ctrl_.end(), 0ULL);
        size_ = 0;
        deleted_count_ = 0;
    }

    [[nodiscard]] HFT_FORCEINLINE std::uint32_t find(const Key& key) const noexcept {
        const std::size_t h = hasher_(key);
        const std::uint8_t h2 = make_h2(h);
        std::size_t group = (h >> 7) & group_mask_;
        std::size_t step = 1;

        while (true) {
            const std::uint64_t word = ctrl_[group];
            std::uint64_t matches = match_mask(word, h2);
            const std::size_t base = group * kGroupWidth;
            while (matches != 0) {
                const std::size_t slot = static_cast<std::size_t>(std::countr_zero(matches)) >> 3;
                if (entries_[base + slot].key == key) [[likely]] {
                    return entries_[base + slot].value;
                }
                matches &= (matches - 1ULL);
            }
            if (zero_byte_mask(word) != 0) [[likely]] {
                return kNullIdx;
            }
            group = (group + step) & group_mask_;
            ++step;
        }
    }

    [[nodiscard]] HFT_FORCEINLINE bool insert(const Key& key, std::uint32_t value) noexcept {
        if ((size_ + deleted_count_) * 8 >= capacity_ * 6) [[unlikely]] {
            if (size_ * 4 >= capacity_ * 3) {
                return false;
            }
            compact_tombstones();
        }

        const std::size_t h = hasher_(key);
        const std::uint8_t h2 = make_h2(h);
        std::size_t group = (h >> 7) & group_mask_;
        std::size_t step = 1;
        std::size_t first_avail_idx = kNullIdx;

        while (true) {
            const std::uint64_t word = ctrl_[group];
            std::uint64_t matches = match_mask(word, h2);
            const std::size_t base = group * kGroupWidth;
            while (matches != 0) {
                const std::size_t slot = static_cast<std::size_t>(std::countr_zero(matches)) >> 3;
                if (entries_[base + slot].key == key) [[unlikely]] {
                    return false;
                }
                matches &= (matches - 1ULL);
            }

            if (first_avail_idx == kNullIdx) {
                const std::uint64_t avail = (~word) & kMsbs;
                if (avail != 0) {
                    const std::size_t slot =
                        static_cast<std::size_t>(std::countr_zero(avail)) >> 3;
                    first_avail_idx = base + slot;
                }
            }

            if (zero_byte_mask(word) != 0) [[likely]] {
                break;
            }
            group = (group + step) & group_mask_;
            ++step;
        }

        HFT_INVARIANT(first_avail_idx != kNullIdx);
        const std::size_t dst_group = first_avail_idx / kGroupWidth;
        const std::size_t dst_slot = first_avail_idx & (kGroupWidth - 1);
        if (get_ctrl(dst_group, dst_slot) == kDeleted) {
            --deleted_count_;
        }
        set_ctrl(dst_group, dst_slot, h2);
        entries_[first_avail_idx].key = key;
        entries_[first_avail_idx].value = value;
        ++size_;
        return true;
    }

    HFT_FORCEINLINE bool erase(const Key& key) noexcept {
        const std::size_t h = hasher_(key);
        const std::uint8_t h2 = make_h2(h);
        std::size_t group = (h >> 7) & group_mask_;
        std::size_t step = 1;

        while (true) {
            const std::uint64_t word = ctrl_[group];
            std::uint64_t matches = match_mask(word, h2);
            const std::size_t base = group * kGroupWidth;
            while (matches != 0) {
                const std::size_t slot = static_cast<std::size_t>(std::countr_zero(matches)) >> 3;
                if (entries_[base + slot].key == key) [[likely]] {
                    if (zero_byte_mask(word) != 0) [[likely]] {
                        set_ctrl(group, slot, kEmpty);
                    } else {
                        set_ctrl(group, slot, kDeleted);
                        ++deleted_count_;
                    }
                    --size_;
                    return true;
                }
                matches &= (matches - 1ULL);
            }
            if (zero_byte_mask(word) != 0) [[likely]] {
                return false;
            }
            group = (group + step) & group_mask_;
            ++step;
        }
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t deleted_count() const noexcept { return deleted_count_; }

private:
    [[nodiscard]] static HFT_FORCEINLINE std::uint8_t make_h2(std::size_t h) noexcept {
        return static_cast<std::uint8_t>(0x80U | (h & 0x7FU));
    }

    [[nodiscard]] static HFT_FORCEINLINE std::uint64_t zero_byte_mask(std::uint64_t v) noexcept {
        return ~(((v & kLow7) + kLow7) | v | kLow7) & kMsbs;
    }

    [[nodiscard]] static HFT_FORCEINLINE std::uint64_t match_mask(std::uint64_t word,
                                                                  std::uint8_t h2) noexcept {
        return zero_byte_mask(word ^ (kOnes * h2));
    }

    [[nodiscard]] HFT_FORCEINLINE std::uint8_t get_ctrl(std::size_t group,
                                                        std::size_t slot) const noexcept {
        return static_cast<std::uint8_t>((ctrl_[group] >> (slot * 8)) & 0xFFU);
    }

    HFT_FORCEINLINE void set_ctrl(std::size_t group, std::size_t slot,
                                  std::uint8_t val) noexcept {
        const std::uint64_t shift = static_cast<std::uint64_t>(slot * 8);
        ctrl_[group] = (ctrl_[group] & ~(0xFFULL << shift)) |
                       (static_cast<std::uint64_t>(val) << shift);
    }

    void compact_tombstones() noexcept {
        for (std::uint64_t& word : ctrl_) {
            for (std::size_t s = 0; s < kGroupWidth; ++s) {
                const std::uint64_t shift = static_cast<std::uint64_t>(s * 8);
                const auto b = static_cast<std::uint8_t>((word >> shift) & 0xFFU);
                const std::uint8_t next = (b & 0x80U) != 0 ? kDeleted : kEmpty;
                word = (word & ~(0xFFULL << shift)) | (static_cast<std::uint64_t>(next) << shift);
            }
        }

        for (std::size_t i = 0; i < capacity_; ++i) {
            while (get_ctrl(i / kGroupWidth, i & (kGroupWidth - 1)) == kDeleted) {
                const std::size_t h = hasher_(entries_[i].key);
                const std::uint8_t h2 = make_h2(h);
                std::size_t group = (h >> 7) & group_mask_;
                std::size_t step = 1;
                std::size_t dst = kNullIdx;

                while (true) {
                    const std::uint64_t avail = (~ctrl_[group]) & kMsbs;
                    if (avail != 0) {
                        const std::size_t slot =
                            static_cast<std::size_t>(std::countr_zero(avail)) >> 3;
                        dst = group * kGroupWidth + slot;
                        break;
                    }
                    group = (group + step) & group_mask_;
                    ++step;
                }

                const std::size_t dst_group = dst / kGroupWidth;
                const std::size_t dst_slot = dst & (kGroupWidth - 1);
                if (dst_group == i / kGroupWidth) {
                    set_ctrl(i / kGroupWidth, i & (kGroupWidth - 1), h2);
                    break;
                }
                if (get_ctrl(dst_group, dst_slot) == kEmpty) {
                    entries_[dst] = entries_[i];
                    set_ctrl(dst_group, dst_slot, h2);
                    set_ctrl(i / kGroupWidth, i & (kGroupWidth - 1), kEmpty);
                    break;
                }
                std::swap(entries_[i], entries_[dst]);
                set_ctrl(dst_group, dst_slot, h2);
            }
        }
        deleted_count_ = 0;
    }

    std::size_t group_mask_{0};
    std::size_t capacity_{0};
    std::size_t size_{0};
    std::size_t deleted_count_{0};
    std::vector<std::uint64_t> ctrl_;
    std::vector<Entry> entries_;
    Hasher hasher_{};
};

}  // namespace hft::exchange
