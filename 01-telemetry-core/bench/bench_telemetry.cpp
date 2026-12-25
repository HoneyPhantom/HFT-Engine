#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <thread>

#include "hft/common/platform.hpp"
#include "hft/common/thread_utils.hpp"
#include "hft/telemetry/async_logger.hpp"
#include "hft/telemetry/hdr_histogram.hpp"
#include "hft/telemetry/tsc_clock.hpp"
#include "hft/telemetry/zero_copy_spsc.hpp"

using hft::common::CoreTopology;
using hft::common::ThreadPath;
using hft::common::pin_thread;
using hft::telemetry::AsyncLogger;
using hft::telemetry::HdrHistogram;
using hft::telemetry::LogKind;
using hft::telemetry::LogLevel;
using hft::telemetry::TscClock;
using hft::telemetry::ZeroCopySPSC;

namespace {

struct alignas(64) Msg {
    std::uint64_t seq{0};
    std::uint64_t tsc{0};
    std::uint8_t pad[48]{};
};

void bench_spsc_throughput(const CoreTopology& topo) {
    constexpr std::uint64_t kTotalMsgs = 20'000'000;
    auto ring = std::make_unique<ZeroCopySPSC<Msg, 65536>>();

    const auto t0 = std::chrono::steady_clock::now();
    std::thread producer([&]() {
        (void)pin_thread({topo.hot_feed_core, ThreadPath::kHotRealtime, 0, 0});
        for (std::uint64_t i = 1; i <= kTotalMsgs; ++i) {
            Msg* slot = nullptr;
            while ((slot = ring->get_write_slot()) == nullptr) {
                hft::common::cpu_relax();
            }
            slot->seq = i;
            slot->tsc = 0;
            ring->commit_write();
        }
    });

    (void)pin_thread({topo.hot_strategy_core, ThreadPath::kHotRealtime, 0, 0});
    std::uint64_t received = 0;
    while (received < kTotalMsgs) {
        const std::size_t drained = ring->consume_batch(
            [](const Msg& slot, std::size_t) { (void)slot.seq; }, 256);
        if (drained != 0) {
            received += drained;
        } else {
            hft::common::cpu_relax();
        }
    }
    producer.join();
    const auto t1 = std::chrono::steady_clock::now();

    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double mops = static_cast<double>(kTotalMsgs) / secs / 1e6;
    std::printf("[ZeroCopySPSC 2-Thread Throughput (64B slot)] %.2f M msgs/sec (%llu msgs in %.3f s)\n",
                mops, static_cast<unsigned long long>(kTotalMsgs), secs);
}

void bench_spsc_oneway_latency(const CoreTopology& topo) {
    constexpr std::size_t kSamples = 1'000'000;
    constexpr std::size_t kFastCycles = 4096;
    auto& clock = TscClock::instance();
    auto ring = std::make_unique<ZeroCopySPSC<Msg, 1024>>();
    HdrHistogram hist(1, 10'000'000, 3);
    auto fast_cycles = std::make_unique<std::array<std::uint64_t, kFastCycles>>();
    fast_cycles->fill(0);

    std::thread consumer([&]() {
        (void)pin_thread({topo.hot_strategy_core, ThreadPath::kHotRealtime, 0, 0});
        std::size_t count = 0;
        while (count < kSamples) {
            const std::size_t drained = ring->consume_batch(
                [&](const Msg& slot, std::size_t idx) {
                    const std::uint64_t tsc = slot.tsc;
                    const std::uint64_t now = (idx == 0) ? TscClock::stop_cycles()
                                                         : TscClock::now_cycles();
                    const std::uint64_t delta = now > tsc ? (now - tsc) : 0;
                    if (delta < kFastCycles) [[likely]] {
                        ++(*fast_cycles)[delta];
                    } else {
                        hist.record(clock.cycles_to_ns(delta));
                    }
                },
                64);
            if (drained != 0) {
                count += drained;
            } else {
                hft::common::cpu_relax();
            }
        }
    });

    (void)pin_thread({topo.hot_feed_core, ThreadPath::kHotRealtime, 0, 0});
    for (std::size_t i = 0; i < kSamples; ++i) {
        Msg* slot = nullptr;
        while ((slot = ring->get_write_slot()) == nullptr) {
            hft::common::cpu_relax();
        }
        slot->seq = i;
        slot->tsc = TscClock::start_cycles();
        ring->commit_write();
        for (int spin = 0; spin < 20; ++spin) {
            hft::common::cpu_relax();
        }
    }

    consumer.join();
    for (std::size_t d = 0; d < kFastCycles; ++d) {
        const std::uint64_t n = (*fast_cycles)[d];
        if (n != 0) {
            hist.record(clock.cycles_to_ns(d), n);
        }
    }
    hist.print_summary(stdout, "ZeroCopySPSC One-Way Latency", "ns");
}

void bench_spsc_single_thread_push_pop() {
    constexpr std::size_t kIters = 2'000'000;
    auto& clock = TscClock::instance();
    auto ring = std::make_unique<ZeroCopySPSC<std::uint64_t, 1024>>();
    HdrHistogram hist(1, 1'000'000, 3);

    std::uint64_t val = 0;
    for (std::size_t i = 0; i < kIters; ++i) {
        const std::uint64_t c0 = TscClock::start_cycles();
        (void)ring->try_push(i);
        (void)ring->try_pop(val);
        const std::uint64_t c1 = TscClock::stop_cycles();
        hist.record(clock.cycles_to_ns(c1 - c0));
    }
    hist.print_summary(stdout, "ZeroCopySPSC Single-Thread Push+Pop", "ns");
}

void bench_async_logger_hot_path(const CoreTopology& topo) {
    constexpr std::size_t kLogs = 1'000'000;
    auto& clock = TscClock::instance();
    {
        std::FILE* sink = std::fopen("/dev/null", "w");
        AsyncLogger logger(sink, LogLevel::kInfo, sink != nullptr, topo.cold_logger_core, true);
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
    {
        std::FILE* sink = std::fopen("/dev/null", "w");
        AsyncLogger logger(sink, LogLevel::kInfo, sink != nullptr, topo.cold_logger_core, true);
        logger.start();

        HdrHistogram hist(1, 1'000'000, 3);
        for (std::size_t i = 0; i < kLogs; ++i) {
            const std::uint64_t c0 = TscClock::start_cycles();
            (void)logger.try_log_event(LogLevel::kInfo, LogKind::kOrderSent, i, 1'502'500, 100, 0, 0);
            const std::uint64_t c1 = TscClock::stop_cycles();
            hist.record(clock.cycles_to_ns(c1 - c0));
        }
        logger.flush();
        logger.stop();
        hist.print_summary(stdout, "AsyncLogger try_log_event", "ns");
    }
}

}  // namespace

int main() {
    auto& clock = TscClock::instance();
    const CoreTopology topo{};
    std::printf("TscClock freq: %llu Hz (cores=%d)\n",
                static_cast<unsigned long long>(clock.freq_hz()),
                hft::common::hardware_core_count());
    bench_spsc_throughput(topo);
    bench_spsc_oneway_latency(topo);
    (void)pin_thread({topo.hot_strategy_core, ThreadPath::kHotRealtime, 0, 0});
    bench_spsc_single_thread_push_pop();
    bench_async_logger_hot_path(topo);
    return 0;
}
