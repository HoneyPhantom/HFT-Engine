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
using hft::common::configure_hot_thread;
using hft::telemetry::AsyncLogger;
using hft::telemetry::HdrHistogram;
using hft::telemetry::LogLevel;
using hft::telemetry::TscClock;
using hft::telemetry::ZeroCopySPSC;

namespace {

struct alignas(64) Msg {
    std::uint64_t seq{0};
    std::uint64_t tsc{0};
    std::uint8_t pad[48]{};
};

void bench_spsc_throughput(const CoreTopology& topo, std::uint32_t comp, std::uint32_t constraint) {
    constexpr std::uint64_t kTotalMsgs = 20'000'000;
    auto ring = std::make_unique<ZeroCopySPSC<Msg, 65536>>();

    const auto t0 = std::chrono::steady_clock::now();
    std::thread producer([&]() {
        configure_hot_thread(topo.hot_feed_core, comp, constraint);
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

    configure_hot_thread(topo.hot_strategy_core, comp, constraint);
    std::uint64_t received = 0;
    while (received < kTotalMsgs) {
        const Msg* slot = ring->peek_read_slot();
        if (slot != nullptr) {
            (void)slot->seq;
            ring->commit_read();
            ++received;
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

void bench_spsc_oneway_latency(const CoreTopology& topo, std::uint32_t comp, std::uint32_t constraint) {
    constexpr std::size_t kSamples = 1'000'000;
    auto& clock = TscClock::instance();
    auto ring = std::make_unique<ZeroCopySPSC<Msg, 1024>>();
    HdrHistogram hist(1, 10'000'000, 3);

    std::thread consumer([&]() {
        configure_hot_thread(topo.hot_strategy_core, comp, constraint);
        std::size_t count = 0;
        while (count < kSamples) {
            const Msg* slot = ring->peek_read_slot();
            if (slot != nullptr) {
                const std::uint64_t now = TscClock::stop_cycles();
                const std::uint64_t delta = now > slot->tsc ? (now - slot->tsc) : 0;
                ring->commit_read();
                hist.record(clock.cycles_to_ns(delta));
                ++count;
            } else {
                hft::common::cpu_relax();
            }
        }
    });

    configure_hot_thread(topo.hot_feed_core, comp, constraint);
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
    constexpr std::size_t kLogs = 100'000;
    auto& clock = TscClock::instance();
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

}  // namespace

int main() {
    auto& clock = TscClock::instance();
    const CoreTopology topo{};
    const auto comp = static_cast<std::uint32_t>(clock.ns_to_cycles(50'000));
    const auto constraint = static_cast<std::uint32_t>(clock.ns_to_cycles(100'000));
    std::printf("TscClock freq: %llu Hz (cores=%d)\n",
                static_cast<unsigned long long>(clock.freq_hz()),
                hft::common::hardware_core_count());
    bench_spsc_throughput(topo, comp, constraint);
    bench_spsc_oneway_latency(topo, comp, constraint);
    configure_hot_thread(topo.hot_strategy_core, comp, constraint);
    bench_spsc_single_thread_push_pop();
    bench_async_logger_hot_path(topo);
    return 0;
}
