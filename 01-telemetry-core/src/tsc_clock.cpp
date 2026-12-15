#include "hft/telemetry/tsc_clock.hpp"

#include <chrono>
#include <thread>

namespace hft::telemetry {

TscClock& TscClock::instance() noexcept {
    static TscClock clock;
    return clock;
}

TscClock::TscClock() noexcept {
    calibrate(20);
}

void TscClock::calibrate(std::uint32_t calibration_ms) noexcept {
#if HFT_ARCH_ARM64
    (void)calibration_ms;
    std::uint64_t freq = 0;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    freq_hz_ = freq;
#else
    if (calibration_ms == 0) {
        calibration_ms = 20;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const std::uint64_t c0 = start_cycles();
    std::this_thread::sleep_for(std::chrono::milliseconds(calibration_ms));
    const std::uint64_t c1 = stop_cycles();
    const auto t1 = std::chrono::steady_clock::now();

    const auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
    if (elapsed_ns > 0 && c1 > c0) {
        const unsigned __int128 num =
            static_cast<unsigned __int128>(c1 - c0) * 1'000'000'000ULL;
        freq_hz_ = static_cast<std::uint64_t>(num / static_cast<std::uint64_t>(elapsed_ns));
    } else {
        freq_hz_ = 1'000'000'000ULL;
    }
#endif

    if (freq_hz_ == 0) {
        freq_hz_ = 1'000'000'000ULL;
    }

    const unsigned __int128 ns_num =
        (static_cast<unsigned __int128>(1'000'000'000ULL) << kShift) + (freq_hz_ / 2);
    mul_ = static_cast<std::uint64_t>(ns_num / freq_hz_);

    const unsigned __int128 cyc_num =
        (static_cast<unsigned __int128>(freq_hz_) << kShift) + 500'000'000ULL;
    inv_mul_ = static_cast<std::uint64_t>(cyc_num / 1'000'000'000ULL);
}

}  // namespace hft::telemetry
