#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

#include "hft/common/platform.hpp"

namespace hft::exchange {

template <int Levels>
class Pricemap {
    static_assert(Levels > 0 && Levels <= 4096, "Levels must be in [1, 4096]");

public:
    static constexpr std::size_t kBlocks = static_cast<std::size_t>((Levels + 63) / 64);

    void clear_all() noexcept {
        mask_level1_.fill(0);
        mask_level2_ = 0;
    }

    HFT_FORCEINLINE void set(int idx) noexcept {
        HFT_INVARIANT(idx >= 0 && idx < Levels);
        const auto uidx = static_cast<std::size_t>(idx);
        const std::size_t l1_idx = uidx >> 6;
        mask_level1_[l1_idx] |= (1ULL << (uidx & 63U));
        mask_level2_ |= (1ULL << l1_idx);
    }

    HFT_FORCEINLINE void clear(int idx) noexcept {
        HFT_INVARIANT(idx >= 0 && idx < Levels);
        const auto uidx = static_cast<std::size_t>(idx);
        const std::size_t l1_idx = uidx >> 6;
        mask_level1_[l1_idx] &= ~(1ULL << (uidx & 63U));
        if (mask_level1_[l1_idx] == 0) {
            mask_level2_ &= ~(1ULL << l1_idx);
        }
    }

    [[nodiscard]] HFT_FORCEINLINE int find_max() const noexcept {
        if (mask_level2_ == 0) {
            return -1;
        }
        const auto l2_bit = static_cast<std::size_t>(63 - std::countl_zero(mask_level2_));
        const auto l1_bit = static_cast<std::size_t>(63 - std::countl_zero(mask_level1_[l2_bit]));
        return static_cast<int>((l2_bit << 6) | l1_bit);
    }

    [[nodiscard]] HFT_FORCEINLINE int find_min() const noexcept {
        if (mask_level2_ == 0) {
            return -1;
        }
        const auto l2_bit = static_cast<std::size_t>(std::countr_zero(mask_level2_));
        const auto l1_bit = static_cast<std::size_t>(std::countr_zero(mask_level1_[l2_bit]));
        return static_cast<int>((l2_bit << 6) | l1_bit);
    }

    [[nodiscard]] HFT_FORCEINLINE int find_prev(int current_idx) const noexcept {
        if (current_idx <= 0 || mask_level2_ == 0) {
            return -1;
        }
        const auto uidx = static_cast<std::size_t>(current_idx);
        const std::size_t l1_idx = uidx >> 6;
        const std::size_t bit = uidx & 63U;

        const std::uint64_t lower_bits = mask_level1_[l1_idx] & ((1ULL << bit) - 1ULL);
        if (lower_bits != 0) {
            return static_cast<int>((l1_idx << 6) | static_cast<std::size_t>(63 - std::countl_zero(lower_bits)));
        }

        const std::uint64_t lower_blocks = mask_level2_ & ((1ULL << l1_idx) - 1ULL);
        if (lower_blocks == 0) {
            return -1;
        }
        const auto prev_l1 = static_cast<std::size_t>(63 - std::countl_zero(lower_blocks));
        const auto prev_bit = static_cast<std::size_t>(63 - std::countl_zero(mask_level1_[prev_l1]));
        return static_cast<int>((prev_l1 << 6) | prev_bit);
    }

    [[nodiscard]] HFT_FORCEINLINE int find_next(int current_idx) const noexcept {
        if (current_idx >= Levels - 1 || mask_level2_ == 0) {
            return -1;
        }
        const auto uidx = static_cast<std::size_t>(current_idx);
        const std::size_t l1_idx = uidx >> 6;
        const std::size_t bit = uidx & 63U;

        const std::uint64_t higher_bits =
            (bit == 63U) ? 0ULL : (mask_level1_[l1_idx] & (~0ULL << (bit + 1U)));
        if (higher_bits != 0) {
            return static_cast<int>((l1_idx << 6) | static_cast<std::size_t>(std::countr_zero(higher_bits)));
        }

        const std::uint64_t higher_blocks =
            (l1_idx >= kBlocks - 1U) ? 0ULL : (mask_level2_ & (~0ULL << (l1_idx + 1U)));
        if (higher_blocks == 0) {
            return -1;
        }
        const auto next_l1 = static_cast<std::size_t>(std::countr_zero(higher_blocks));
        const auto next_bit = static_cast<std::size_t>(std::countr_zero(mask_level1_[next_l1]));
        return static_cast<int>((next_l1 << 6) | next_bit);
    }

private:
    std::array<std::uint64_t, kBlocks> mask_level1_{};
    std::uint64_t mask_level2_{0};
};

}  // namespace hft::exchange
