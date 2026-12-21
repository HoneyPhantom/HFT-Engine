#include <chrono>
#include <cstdint>
#include <cstdio>

#include "hft/common/thread_utils.hpp"
#include "hft/strategy/microprice_strategy.hpp"
#include "hft/telemetry/hdr_histogram.hpp"
#include "hft/telemetry/tsc_clock.hpp"

using namespace hft::common;
using namespace hft::strategy;
using hft::telemetry::HdrHistogram;
using hft::telemetry::TscClock;

int main() {
    auto& clock = TscClock::instance();
    configure_hot_thread(CoreTopology{}.hot_strategy_core,
                         static_cast<std::uint32_t>(clock.ns_to_cycles(50'000)),
                         static_cast<std::uint32_t>(clock.ns_to_cycles(100'000)));

    MicropriceImbalanceStrategy strat;

    BookSnapshot<5> snap{};
    snap.symbol_id = 1;
    snap.valid = true;
    snap.bid_depth = 3;
    snap.ask_depth = 3;
    snap.bids[0] = {1'000'000, 200};
    snap.bids[1] = {999'900, 150};
    snap.bids[2] = {999'800, 100};
    snap.asks[0] = {1'000'200, 50};
    snap.asks[1] = {1'000'300, 100};
    snap.asks[2] = {1'000'400, 150};

    OrderIntent intent{};
    for (std::size_t i = 0; i < 20'000; ++i) {
        snap.bids[0].qty = (i & 1U) == 0 ? 250 : 60;
        (void)strat.evaluate(snap, intent);
    }
    strat.reset();

    constexpr std::size_t kIters = 2'000'000;
    HdrHistogram hist(1, 1'000'000, 3);
    std::uint64_t triggered = 0;

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < kIters; ++i) {
        snap.seq_num = i + 1;
        snap.local_ts_ns = (i + 1) * 100;
        snap.bids[0].qty = (i & 1U) == 0 ? 250 : 60;
        const std::uint64_t c0 = TscClock::start_cycles();
        if (strat.evaluate(snap, intent)) {
            ++triggered;
        }
        const std::uint64_t c1 = TscClock::stop_cycles();
        hist.record(clock.cycles_to_ns(c1 - c0));
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double mops = static_cast<double>(kIters) / secs / 1e6;

    std::printf("[Strategy Evaluate Throughput] %.2f M evals/sec (triggered=%llu, %.3f s)\n",
                mops, static_cast<unsigned long long>(triggered), secs);
    hist.print_summary(stdout, "MicropriceImbalanceStrategy::evaluate", "ns");
    return 0;
}
