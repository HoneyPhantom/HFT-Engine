#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hft/common/platform.hpp"
#include "hft/common/types.hpp"

namespace hft::feed {

enum class FeedSource : std::uint8_t {
    kFeedA = 0,
    kFeedB = 1,
};

enum class ArbitrateOutcome : std::uint8_t {
    kAccepted = 0,
    kDuplicate,
    kGapDetected,
    kRecoveredLate,
    kOutOfWindowDrop,
};

struct ArbitratorStats {
    std::uint64_t accepted{0};
    std::uint64_t duplicates{0};
    std::uint64_t gaps{0};
    std::uint64_t missing_msgs{0};
    std::uint64_t recovered_late{0};
    std::uint64_t out_of_window{0};
    std::uint64_t a_wins{0};
    std::uint64_t b_wins{0};
    common::SeqNum highest_seq{0};
    common::SeqNum expected_seq{1};
    common::SeqNum last_gap_start{0};
    common::SeqNum last_gap_end{0};
};

class FeedArbitrator {
public:
    static constexpr std::size_t kWindowSize = 256;
    static constexpr std::size_t kWords = kWindowSize / 64;

    explicit FeedArbitrator(common::SeqNum initial_expected_seq = 1) noexcept;

    void reset(common::SeqNum initial_expected_seq = 1) noexcept;

    [[nodiscard]] ArbitrateOutcome on_packet(FeedSource src, common::SeqNum seq) noexcept;

    [[nodiscard]] const ArbitratorStats& stats() const noexcept { return stats_; }

    [[nodiscard]] static constexpr bool is_accepted_outcome(ArbitrateOutcome o) noexcept {
        return o == ArbitrateOutcome::kAccepted ||
               o == ArbitrateOutcome::kGapDetected ||
               o == ArbitrateOutcome::kRecoveredLate;
    }

private:
    [[nodiscard]] HFT_FORCEINLINE bool test_bit(common::SeqNum seq) const noexcept {
        const std::size_t idx = static_cast<std::size_t>(seq & (kWindowSize - 1));
        return (seen_bits_[idx >> 6] & (1ULL << (idx & 63U))) != 0;
    }

    HFT_FORCEINLINE void set_bit(common::SeqNum seq) noexcept {
        const std::size_t idx = static_cast<std::size_t>(seq & (kWindowSize - 1));
        seen_bits_[idx >> 6] |= (1ULL << (idx & 63U));
    }

    HFT_FORCEINLINE void clear_bit(common::SeqNum seq) noexcept {
        const std::size_t idx = static_cast<std::size_t>(seq & (kWindowSize - 1));
        seen_bits_[idx >> 6] &= ~(1ULL << (idx & 63U));
    }

    void advance_window(common::SeqNum new_highest) noexcept;

    std::array<std::uint64_t, kWords> seen_bits_{};
    ArbitratorStats stats_{};
};

}  // namespace hft::feed
