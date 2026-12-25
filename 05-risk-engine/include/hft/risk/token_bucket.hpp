#pragma once

#include <cstdint>

#include "hft/common/platform.hpp"

namespace hft::risk {

class DeterministicTokenBucket {
public:
    static constexpr std::uint64_t kScale = 1'000'000'000ULL;

    explicit DeterministicTokenBucket(std::uint32_t rate_per_sec = 0) noexcept
        : capacity_scaled_(static_cast<std::uint64_t>(rate_per_sec) * kScale),
          tokens_scaled_(static_cast<std::uint64_t>(rate_per_sec) * kScale),
          rate_per_sec_(rate_per_sec) {}

    void reconfigure(std::uint32_t rate_per_sec) noexcept {
        rate_per_sec_ = rate_per_sec;
        capacity_scaled_ = static_cast<std::uint64_t>(rate_per_sec) * kScale;
        if (!initialized_ || tokens_scaled_ > capacity_scaled_) {
            tokens_scaled_ = capacity_scaled_;
        }
    }

    void reset() noexcept {
        initialized_ = false;
        last_ns_ = 0;
        tokens_scaled_ = capacity_scaled_;
    }

    [[nodiscard]] HFT_FORCEINLINE bool allow(std::uint64_t now_ns) noexcept {
        if (rate_per_sec_ == 0) {
            return true;
        }
        refill(now_ns);
        if (tokens_scaled_ >= kScale) [[likely]] {
            tokens_scaled_ -= kScale;
            return true;
        }
        return false;
    }

private:
    HFT_FORCEINLINE void refill(std::uint64_t now_ns) noexcept {
        if (!initialized_) [[unlikely]] {
            initialized_ = true;
            last_ns_ = now_ns;
            tokens_scaled_ = capacity_scaled_;
            return;
        }
        if (now_ns <= last_ns_) {
            return;
        }
        const std::uint64_t dt = now_ns - last_ns_;
        last_ns_ = now_ns;

        const unsigned __int128 add =
            static_cast<unsigned __int128>(dt) * static_cast<unsigned __int128>(rate_per_sec_);
        const unsigned __int128 updated =
            static_cast<unsigned __int128>(tokens_scaled_) + add;
        tokens_scaled_ = (updated > capacity_scaled_)
                             ? capacity_scaled_
                             : static_cast<std::uint64_t>(updated);
    }

    std::uint64_t capacity_scaled_{0};
    std::uint64_t tokens_scaled_{0};
    std::uint64_t last_ns_{0};
    std::uint32_t rate_per_sec_{0};
    bool initialized_{false};
};

}  // namespace hft::risk
