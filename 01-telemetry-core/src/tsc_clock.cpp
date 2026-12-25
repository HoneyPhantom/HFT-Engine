#include "hft/telemetry/tsc_clock.hpp"

#include <chrono>
#include <thread>

namespace hft::telemetry {

namespace {

constexpr std::uint32_t kShift = 32;

std::uint64_t measure_freq_hz(std::uint32_t calibration_ms) noexcept {
#if HFT_ARCH_ARM64
    (void)calibration_ms;
    std::uint64_t freq = 0;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    return freq == 0 ? 1'000'000'000ULL : freq;
#else
    if (calibration_ms == 0) {
        calibration_ms = 20;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const std::uint64_t c0 = TscClock::start_cycles();
    std::this_thread::sleep_for(std::chrono::milliseconds(calibration_ms));
    const std::uint64_t c1 = TscClock::stop_cycles();
    const auto t1 = std::chrono::steady_clock::now();

    const auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
    if (elapsed_ns > 0 && c1 > c0) {
        const unsigned __int128 num =
            static_cast<unsigned __int128>(c1 - c0) * 1'000'000'000ULL;
        const auto freq = static_cast<std::uint64_t>(num / static_cast<std::uint64_t>(elapsed_ns));
        return freq == 0 ? 1'000'000'000ULL : freq;
    }
    return 1'000'000'000ULL;
#endif
}

constexpr std::uint64_t compute_mul(std::uint64_t freq_hz) noexcept {
    const unsigned __int128 ns_num =
        (static_cast<unsigned __int128>(1'000'000'000ULL) << kShift) + (freq_hz / 2);
    return static_cast<std::uint64_t>(ns_num / freq_hz);
}

constexpr std::uint64_t compute_inv_mul(std::uint64_t freq_hz) noexcept {
    const unsigned __int128 cyc_num =
        (static_cast<unsigned __int128>(freq_hz) << kShift) + 500'000'000ULL;
    return static_cast<std::uint64_t>(cyc_num / 1'000'000'000ULL);
}

}  // namespace

TscClock& TscClock::instance() noexcept {
    static TscClock clock;
    return clock;
}

TscClock::TscClock() noexcept
    : freq_hz_(measure_freq_hz(20)),
      mul_(compute_mul(freq_hz_)),
      inv_mul_(compute_inv_mul(freq_hz_)) {}

void TscClock::calibrate(std::uint32_t calibration_ms) noexcept {
    freq_hz_ = measure_freq_hz(calibration_ms);
    mul_ = compute_mul(freq_hz_);
    inv_mul_ = compute_inv_mul(freq_hz_);
}

}  // namespace hft::telemetry
