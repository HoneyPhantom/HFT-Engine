#pragma once

#include <cstdint>

#include "hft/common/platform.hpp"

namespace hft::telemetry {

class TscClock {
public:
    static TscClock& instance() noexcept;

    void calibrate(std::uint32_t calibration_ms = 20) noexcept;

    [[nodiscard]] static HFT_FORCEINLINE std::uint64_t now_cycles() noexcept {
#if HFT_ARCH_X86_64
        std::uint32_t lo = 0;
        std::uint32_t hi = 0;
        asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
        return (static_cast<std::uint64_t>(hi) << 32) | lo;
#elif HFT_ARCH_ARM64
        std::uint64_t val = 0;
        asm volatile("mrs %0, cntvct_el0" : "=r"(val));
        return val;
#endif
    }

    [[nodiscard]] static HFT_FORCEINLINE std::uint64_t start_cycles() noexcept {
#if HFT_ARCH_X86_64
        std::uint32_t lo = 0;
        std::uint32_t hi = 0;
        asm volatile("lfence\n\trdtsc" : "=a"(lo), "=d"(hi)::"memory");
        return (static_cast<std::uint64_t>(hi) << 32) | lo;
#elif HFT_ARCH_ARM64
        std::uint64_t val = 0;
        asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(val)::"memory");
        return val;
#endif
    }

    [[nodiscard]] static HFT_FORCEINLINE std::uint64_t stop_cycles() noexcept {
#if HFT_ARCH_X86_64
        std::uint32_t lo = 0;
        std::uint32_t hi = 0;
        std::uint32_t aux = 0;
        asm volatile("rdtscp\n\tlfence" : "=a"(lo), "=d"(hi), "=c"(aux)::"memory");
        return (static_cast<std::uint64_t>(hi) << 32) | lo;
#elif HFT_ARCH_ARM64
        std::uint64_t val = 0;
        asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(val)::"memory");
        return val;
#endif
    }

    [[nodiscard]] HFT_FORCEINLINE std::uint64_t cycles_to_ns(std::uint64_t cycles) const noexcept {
        HFT_INVARIANT(mul_ > 0);
        const unsigned __int128 prod = static_cast<unsigned __int128>(cycles) * mul_;
        return static_cast<std::uint64_t>((prod + (1ULL << (kShift - 1))) >> kShift);
    }

    [[nodiscard]] HFT_FORCEINLINE std::uint64_t ns_to_cycles(std::uint64_t ns) const noexcept {
        HFT_INVARIANT(inv_mul_ > 0);
        const unsigned __int128 prod = static_cast<unsigned __int128>(ns) * inv_mul_;
        return static_cast<std::uint64_t>((prod + (1ULL << (kShift - 1))) >> kShift);
    }

    [[nodiscard]] std::uint64_t now_ns() const noexcept {
        return cycles_to_ns(now_cycles());
    }

    [[nodiscard]] std::uint64_t freq_hz() const noexcept { return freq_hz_; }

private:
    TscClock() noexcept;

    static constexpr std::uint32_t kShift = 32;
    std::uint64_t freq_hz_{0};
    std::uint64_t mul_{0};
    std::uint64_t inv_mul_{0};
};

}  // namespace hft::telemetry
