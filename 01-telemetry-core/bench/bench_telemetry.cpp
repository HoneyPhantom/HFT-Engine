#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <thread>

#include "hft/common/platform.hpp"
#include "hft/telemetry/async_logger.hpp"
#include "hft/telemetry/hdr_histogram.hpp"
#include "hft/telemetry/spsc_ring_buffer.hpp"
#include "hft/telemetry/tsc_clock.hpp"

using hft::telemetry::AsyncLogger;
using hft::telemetry::HdrHistogram;
using hft::telemetry::LogLevel;
using hft::telemetry::SpscRingBuffer;
using hft::telemetry::TscClock;

namespace {

struct Msg {
    std::uint64_t seq{0};
    std::uint64_t tsc{0};
};

void bench_spsc_throughput() {
    constexpr std::uint64_t kTotalMsgs = 20'000'000;
    auto ring = std::make_unique<SpscRingBuffer<Msg, 65536>>();

    const auto t0 = std::chrono::steady_clock::now();
    std::thread producer([&]() {
        for (std::uint64_t i = 1; i <= kTotalMsgs; ++i) {
            Msg m{i, 0};
            while (!ring->try_push(m)) {
                hft::common::cpu_relax();
            }
        }
    });

    std::uint64_t received = 0;
    Msg out;
    while (received < kTotalMsgs) {
        if (ring->try_pop(out)) {
            ++received;
        } else {
            hft::common::cpu_relax();
        }
    }
    producer.join();
    const auto t1 = std::chrono::steady_clock::now();

    const double secs =
        std::chrono::duration<double>(t1 - t0).count();
    const double mops = static_cast<double>(kTotalMsgs) / secs / 1e6;
    std::printf("[SPSC 2-Thread Throughput] %.2f M msgs/sec (%llu msgs in %.3f s)\n",
                mops, static_cast<unsigned long long>(kTotalMsgs), secs);
}

void bench_spsc_oneway_latency() {
    constexpr std::size_t kSamples = 1'000'000;
    auto& clock = TscClock::instance();
    auto ring = std::make_unique<SpscRingBuffer<Msg, 1024>>();
    HdrHistogram hist(1, 10'000'000, 3);

    std::thread consumer([&]() {
        std::size_t count = 0;
        Msg out;
        while (count < kSamples) {
            if (ring->try_pop(out)) {
                const std::uint64_t now = TscClock::stop_cycles();
                const std::uint64_t delta = now > out.tsc ? (now - out.tsc) : 0;
                hist.record(clock.cycles_to_ns(delta));
                ++count;
            } else {
                hft::common::cpu_relax();
            }
        }
    });

    for (std::size_t i = 0; i < kSamples; ++i) {
        Msg m{i, TscClock::start_cycles()};
        while (!ring->try_push(m)) {
            hft::common::cpu_relax();
        }
        for (int spin = 0; spin < 20; ++spin) {
            hft::common::cpu_relax();
        }
    }

    consumer.join();
    hist.print_summary(stdout, "SPSC One-Way Latency", "ns");
}

void bench_spsc_single_thread_push_pop() {
    constexpr std::size_t kIters = 2'000'000;
    auto& clock = TscClock::instance();
    auto ring = std::make_unique<SpscRingBuffer<std::uint64_t, 1024>>();
    HdrHistogram hist(1, 1'000'000, 3);

    std::uint64_t val = 0;
    for (std::size_t i = 0; i < kIters; ++i) {
        const std::uint64_t c0 = TscClock::start_cycles();
        (void)ring->try_push(i);
        (void)ring->try_pop(val);
        const std::uint64_t c1 = TscClock::stop_cycles();
        hist.record(clock.cycles_to_ns(c1 - c0));
    }
    hist.print_summary(stdout, "SPSC Single-Thread Push+Pop", "ns");
}

void bench_async_logger_hot_path() {
    constexpr std::size_t kLogs = 100'000;
    auto& clock = TscClock::instance();
    std::FILE* sink = std::fopen("/dev/null", "w");
    AsyncLogger logger(sink, LogLevel::kInfo, sink != nullptr);
    logger.start();

    HdrHistogram hist(1, 1'000'000, 3);
    for (std::size_t i = 0; i < kLogs; ++i) {
        const std::uint64_t c0 = TscClock::start_cycles();
        (void)logger.try_logf(LogLevel::kInfo, "order=%zu px=150.25 qty=100", i);
        const std::uint64_t c1 = TscClock::stop_cycles();
        hist.record(clock.cycles_to_ns(c1 - c0));
    }
    logger.flush();
    logger.stop();
    hist.print_summary(stdout, "AsyncLogger try_logf", "ns");
}

}  // namespace

int main() {
    auto& clock = TscClock::instance();
    std::printf("TscClock freq: %llu Hz\n",
                static_cast<unsigned long long>(clock.freq_hz()));
    bench_spsc_throughput();
    bench_spsc_oneway_latency();
    bench_spsc_single_thread_push_pop();
    bench_async_logger_hot_path();
    return 0;
}
