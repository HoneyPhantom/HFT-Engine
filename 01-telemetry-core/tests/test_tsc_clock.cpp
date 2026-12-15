#include "hft/telemetry/tsc_clock.hpp"

#include <chrono>
#include <thread>

#include "hft/common/testing.hpp"

using hft::telemetry::TscClock;

HFT_TEST("tsc_clock_monotonic_and_calibrated") {
    auto& clock = TscClock::instance();
    HFT_CHECK(clock.freq_hz() > 0);

    const std::uint64_t c0 = TscClock::start_cycles();
    const auto t0 = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    const std::uint64_t c1 = TscClock::stop_cycles();
    const auto t1 = std::chrono::steady_clock::now();

    HFT_CHECK(c1 > c0);
    const std::uint64_t tsc_ns = clock.cycles_to_ns(c1 - c0);
    const auto steady_ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());

    HFT_CHECK(tsc_ns >= 10'000'000ULL);
    const std::uint64_t diff = tsc_ns > steady_ns ? (tsc_ns - steady_ns) : (steady_ns - tsc_ns);
    HFT_CHECK(diff * 100 < steady_ns * 5);
}

HFT_TEST("tsc_clock_round_trip_conversion") {
    const auto& clock = TscClock::instance();
    const std::uint64_t cycles = clock.ns_to_cycles(1'000'000ULL);
    const std::uint64_t back_ns = clock.cycles_to_ns(cycles);
    const std::uint64_t err = back_ns > 1'000'000ULL ? (back_ns - 1'000'000ULL)
                                                     : (1'000'000ULL - back_ns);
    HFT_CHECK(err < 100);
}

HFT_TEST_MAIN()
